#!/usr/bin/env python3
r"""Usage Buddy helper for Windows.

Reads how much of the Claude and OpenAI (Codex) usage limits are used, with
the sign-ins that Claude Code and the Codex CLI already keep on this
computer, and sends the numbers to the Usage Buddy gadget over Bluetooth.

This is the Windows counterpart of mac-helper/src/main.swift: keep the two in
step. It also runs on macOS and Linux, which is how it can be tried without
a Windows PC, but on a Mac the Swift helper is the one to install.

What it touches:
  - Claude Code's sign-in: %USERPROFILE%\.claude\.credentials.json, or the
    folder in CLAUDE_CONFIG_DIR (on macOS also the Keychain item
    "Claude Code-credentials"). Read only, never changed or renewed.
  - Codex's sign-in: %USERPROFILE%\.codex\auth.json, or the folder in
    CODEX_HOME. Read only.
  - https://api.anthropic.com/api/oauth/usage and
    https://chatgpt.com/backend-api/wham/usage, the same usage pages the
    two tools read themselves. These are not documented public APIs.
  - The gadget, which only ever receives percentages and reset times.

    python usagebuddy.py --once          print what it finds and quit
    python usagebuddy.py                 run, logging to this window
    pythonw usagebuddy.py --background   run with no window, logging to
                                         %LOCALAPPDATA%\UsageBuddy\UsageBuddy.log
                                         (what the installer sets up)

Needs Python 3.10 or newer and the bleak package (pip install bleak).
"""

import argparse
import asyncio
import base64
import getpass
import json
import logging
import os
import re
import subprocess
import sys
import time
import urllib.error
import urllib.request
from dataclasses import dataclass
from datetime import datetime, timezone
from logging.handlers import RotatingFileHandler
from typing import Callable, Optional

HELPER_VERSION = "1.0"
USER_AGENT = "UsageBuddy/" + HELPER_VERSION

# Must match firmware/src/config.h.
SERVICE_UUID = "a3c10001-cc9c-40ae-bc85-ab6bd2250827"
RX_UUID = "a3c10002-cc9c-40ae-bc85-ab6bd2250827"
DEVICE_NAME = "usage-buddy"
OLD_DEVICE_NAME = "UsageBuddy"  # firmware before 16 December 2026

CLAUDE_USAGE_URL = "https://api.anthropic.com/api/oauth/usage"
CODEX_USAGE_URL = "https://chatgpt.com/backend-api/wham/usage"

CLAUDE_POLL_SECONDS = 180
CODEX_POLL_SECONDS = 300
RESEND_SECONDS = 60
TICK_SECONDS = 15
CHUNK_BYTES = 100

# The "st" values the gadget understands (firmware/src/model.h).
ST_ABSENT = 0
ST_LIVE = 1
ST_SIGN_IN = 2
ST_UNAVAILABLE = 3

log = logging.getLogger("usagebuddy")


# ---------------------------------------------------------------- Readings

@dataclass
class Reading:
    """One account's numbers. A percent of -1 means the plan has no such
    window; a reset time of 0 means unknown, or the window has not started."""
    session: int = -1
    session_reset: int = 0
    week: int = -1
    week_reset: int = 0
    fetched_at: float = 0.0


@dataclass
class FetchResult:
    kind: str  # "ok", "no_login", "sign_in" or "failed"
    reading: Optional[Reading] = None
    why: str = ""
    retry_after: Optional[float] = None


def percent_text(value: int) -> str:
    return "none" if value < 0 else "%d%%" % value


# ----------------------------------------------------------- Small helpers

def number(value) -> Optional[float]:
    if isinstance(value, bool):
        return None
    if isinstance(value, (int, float)):
        return float(value)
    if isinstance(value, str):
        try:
            return float(value)
        except ValueError:
            return None
    return None


def json_object(data) -> Optional[dict]:
    try:
        value = json.loads(data)
    except (ValueError, TypeError):
        return None
    return value if isinstance(value, dict) else None


def parse_iso_date(text) -> Optional[float]:
    """Unix seconds for a time such as 2026-12-13T10:00:00.123Z, or None."""
    if not isinstance(text, str) or not text.strip():
        return None
    text = re.sub(r"\.\d+", "", text.strip(), count=1)  # fractional seconds
    if text[-1] in "Zz":
        text = text[:-1] + "+00:00"  # Python 3.10 does not read "Z"
    try:
        moment = datetime.fromisoformat(text)
    except ValueError:
        return None
    if moment.tzinfo is None:
        moment = moment.replace(tzinfo=timezone.utc)
    return moment.timestamp()


def http_get(url: str, headers: dict):
    """A blocking GET: (status, body, Retry-After header), or None without a connection."""
    request = urllib.request.Request(url, headers=headers, method="GET")
    try:
        with urllib.request.urlopen(request, timeout=30) as response:
            return response.status, response.read(), response.headers.get("Retry-After")
    except urllib.error.HTTPError as error:
        try:
            body = error.read()
        except OSError:
            body = b""
        return error.code, body, error.headers.get("Retry-After") if error.headers else None
    except (urllib.error.URLError, OSError, ValueError):
        return None


def retry_seconds(header) -> Optional[float]:
    value = number(header)
    return value if value is not None and value >= 0 else None


def answer_to_result(response, parse: Callable, now: float, tool: str) -> FetchResult:
    """Turns an HTTP answer into a FetchResult, the same way for both accounts."""
    if response is None:
        return FetchResult("failed", why="no connection")
    status, body, retry_after = response
    if 200 <= status < 300:
        reading = parse(body, now)
        if reading is not None:
            return FetchResult("ok", reading=reading)
        return FetchResult("failed", why="the answer had no session or weekly limit in it")
    if status in (401, 403):
        return FetchResult("sign_in", why="the sign-in was refused; use %s once to renew it" % tool)
    if status == 429:
        return FetchResult("failed", why="asked to slow down", retry_after=retry_seconds(retry_after))
    return FetchResult("failed", why="HTTP %d" % status)


# ------------------------------------------------------------------ Claude

@dataclass
class ClaudeToken:
    access: str
    expires_at_ms: Optional[float]

    def expired(self, now: float) -> bool:
        if self.expires_at_ms is None:
            return False
        return self.expires_at_ms / 1000 <= now + 60


def parse_claude_credentials(text) -> Optional[ClaudeToken]:
    root = json_object(text)
    if root is None:
        return None
    nested = root.get("claudeAiOauth")
    entry = nested if isinstance(nested, dict) else root
    access = entry.get("accessToken")
    if not isinstance(access, str) or not access:
        return None
    return ClaudeToken(access, number(entry.get("expiresAt")))


def decode_keychain_output(raw: str) -> str:
    """`security -w` prints a secret with unusual bytes as one long hex string."""
    text = raw.strip()
    if text and len(text) % 2 == 0 and re.fullmatch(r"[0-9a-fA-F]+", text):
        try:
            return bytes.fromhex(text).decode("utf-8")
        except (ValueError, UnicodeDecodeError):
            return text
    return text


def claude_keychain_tokens() -> list:
    """macOS only: the sign-in Claude Code keeps in the Keychain."""
    if sys.platform != "darwin":
        return []
    service = "Claude Code-credentials"
    attempts = [
        ["find-generic-password", "-a", getpass.getuser(), "-w", "-s", service],
        ["find-generic-password", "-w", "-s", service],
    ]
    for arguments in attempts:
        try:
            done = subprocess.run(["/usr/bin/security"] + arguments, capture_output=True,
                                  text=True, timeout=30, stdin=subprocess.DEVNULL)
        except (OSError, subprocess.SubprocessError):
            continue
        if done.returncode == 0:
            token = parse_claude_credentials(decode_keychain_output(done.stdout))
            if token is not None:
                return [token]
    return []


def claude_config_dirs() -> list:
    folders = []
    custom = os.environ.get("CLAUDE_CONFIG_DIR", "").strip()
    if custom:
        folders.append(os.path.expanduser(custom))
    folders.append(os.path.join(os.path.expanduser("~"), ".claude"))
    return folders


def claude_file_tokens() -> list:
    tokens = []
    for folder in claude_config_dirs():
        try:
            with open(os.path.join(folder, ".credentials.json"), encoding="utf-8-sig") as handle:
                token = parse_claude_credentials(handle.read())
        except (OSError, UnicodeDecodeError):
            continue
        if token is not None:
            tokens.append(token)
    return tokens


def read_claude_token(now: float) -> Optional[ClaudeToken]:
    found = claude_keychain_tokens() + claude_file_tokens()
    for token in found:
        if not token.expired(now):
            return token
    return found[0] if found else None


def parse_claude_usage(data, now: float) -> Optional[Reading]:
    root = json_object(data)
    if root is None:
        return None

    def window(key):
        entry = root.get(key)
        if not isinstance(entry, dict):
            return None
        used = number(entry.get("utilization"))
        if used is None:
            return None
        reset = parse_iso_date(entry.get("resets_at"))
        return max(0, int(round(used))), int(reset) if reset is not None else 0

    session = window("five_hour")
    week = window("seven_day")
    if session is None and week is None:
        return None

    reading = Reading(fetched_at=now)
    if session is not None:
        # A 5-hour window whose reset has passed (or that has none) is not running.
        if session[1] > int(now):
            reading.session, reading.session_reset = session
        else:
            reading.session = 0
    if week is not None:
        reading.week, reading.week_reset = week
    return reading


def fetch_claude() -> FetchResult:
    now = time.time()
    token = read_claude_token(now)
    if token is None:
        return FetchResult("no_login")
    if token.expired(now):
        return FetchResult("sign_in", why="the saved Claude Code sign-in has run out; "
                                          "use Claude Code once to renew it")
    headers = {
        "Authorization": "Bearer " + token.access,
        "anthropic-beta": "oauth-2025-04-20",
        "Accept": "application/json",
        "User-Agent": USER_AGENT,
    }
    return answer_to_result(http_get(CLAUDE_USAGE_URL, headers), parse_claude_usage, now,
                            "Claude Code")


# ----------------------------------------------------------- OpenAI (Codex)

@dataclass
class CodexAuth:
    access: str
    account_id: Optional[str]
    expires_at: Optional[float]

    def expired(self, now: float) -> bool:
        if self.expires_at is None:
            return False
        return self.expires_at <= now + 60


def jwt_expiry(token: str) -> Optional[float]:
    """The "exp" claim of a JWT, read without checking the signature."""
    parts = token.split(".")
    if len(parts) < 2:
        return None
    payload = parts[1] + "=" * (-len(parts[1]) % 4)
    try:
        claims = json_object(base64.urlsafe_b64decode(payload))
    except (ValueError, TypeError):
        return None
    return number(claims.get("exp")) if claims else None


def codex_home() -> str:
    custom = os.environ.get("CODEX_HOME", "").strip()
    if custom:
        return os.path.expanduser(custom)
    return os.path.join(os.path.expanduser("~"), ".codex")


def parse_codex_auth(text) -> Optional[CodexAuth]:
    root = json_object(text)
    tokens = root.get("tokens") if root else None
    if not isinstance(tokens, dict):
        return None
    access = tokens.get("access_token")
    if not isinstance(access, str) or not access:
        return None
    account_id = tokens.get("account_id")
    if not isinstance(account_id, str) or not account_id:
        account_id = None
    return CodexAuth(access, account_id, jwt_expiry(access))


def read_codex_auth() -> Optional[CodexAuth]:
    try:
        with open(os.path.join(codex_home(), "auth.json"), encoding="utf-8-sig") as handle:
            return parse_codex_auth(handle.read())
    except (OSError, UnicodeDecodeError):
        return None


def parse_codex_usage(data, now: float) -> Optional[Reading]:
    root = json_object(data)
    limit = root.get("rate_limit") if root else None
    if not isinstance(limit, dict):
        return None

    reading = Reading(fetched_at=now)
    found = False
    # The two slots are positional: a weekly-only plan puts its week in the
    # first one. Tell them apart by length.
    for slot in ("primary_window", "secondary_window"):
        entry = limit.get(slot)
        if not isinstance(entry, dict):
            continue
        length = number(entry.get("limit_window_seconds"))
        used = number(entry.get("used_percent"))
        if length is None or used is None:
            continue
        reset = 0
        reset_at = number(entry.get("reset_at"))
        reset_after = number(entry.get("reset_after_seconds"))
        if reset_at is not None:
            reset = int(reset_at)
        elif reset_after is not None:
            reset = int(now + reset_after)
        percent = max(0, int(round(used)))
        if 14_400 <= int(length) <= 21_600:  # about 5 hours
            reading.session, reading.session_reset = percent, reset
            found = True
        elif 518_400 <= int(length) <= 691_200:  # about 7 days
            reading.week, reading.week_reset = percent, reset
            found = True
    return reading if found else None


def fetch_codex() -> FetchResult:
    now = time.time()
    auth = read_codex_auth()
    if auth is None:
        return FetchResult("no_login")
    if auth.expired(now):
        return FetchResult("sign_in", why="the saved Codex sign-in has run out; "
                                          "use Codex once to renew it")
    headers = {
        "Authorization": "Bearer " + auth.access,
        "Accept": "application/json",
        "User-Agent": USER_AGENT,
    }
    if auth.account_id:
        headers["ChatGPT-Account-Id"] = auth.account_id
    return answer_to_result(http_get(CODEX_USAGE_URL, headers), parse_codex_usage, now, "Codex")


# ------------------------------------------------------ Polling and sending

class Provider:
    def __init__(self, key: str, name: str, interval: float, fetch: Callable[[], FetchResult]):
        self.key = key  # "c" or "o" in the message
        self.name = name
        self.interval = interval
        self.fetch = fetch
        self.polled = False
        self.status = ST_UNAVAILABLE
        self.reading: Optional[Reading] = None
        self.next_poll = 0.0
        self.in_flight = False
        self.failures = 0
        self.last_note = ""

    def apply(self, result: FetchResult, now: float) -> None:
        self.polled = True
        if result.kind == "ok":
            self.status = ST_LIVE
            self.reading = result.reading
            self.failures = 0
            self.next_poll = now + self.interval
            note = "%s: reading usage" % self.name
        elif result.kind == "no_login":
            self.status = ST_ABSENT
            self.reading = None
            self.failures = 0
            self.next_poll = now + 120
            note = "%s: no sign-in found on this computer; its page stays in demo mode" % self.name
        elif result.kind == "sign_in":
            self.status = ST_SIGN_IN
            self.failures = 0
            self.next_poll = now + 120
            note = "%s: %s" % (self.name, result.why)
        else:
            self.failures += 1
            wait = max(result.retry_after or 0, min(600 * self.failures, 1800))
            self.status = ST_LIVE if self.reading is not None else ST_UNAVAILABLE
            self.next_poll = now + wait
            note = "%s: could not read usage (%s); will retry" % (self.name, result.why)
        if note != self.last_note:
            self.last_note = note
            log.info(note)


def make_providers() -> list:
    return [
        Provider("c", "Claude", CLAUDE_POLL_SECONDS, fetch_claude),
        Provider("o", "OpenAI", CODEX_POLL_SECONDS, fetch_codex),
    ]


def build_message(providers: list, now: float) -> Optional[bytes]:
    """The one line of JSON the gadget reads (see AGENTS.md), or None if
    there is nothing to say yet."""
    root = {"v": 1, "now": int(now)}
    has_entries = False
    for provider in providers:
        if not provider.polled:
            continue
        entry = {"st": provider.status}
        reading = provider.reading
        if reading is not None and provider.status != ST_ABSENT:
            entry.update({
                "s": reading.session,
                "sr": reading.session_reset,
                "w": reading.week,
                "wr": reading.week_reset,
                "a": max(0, int(now - reading.fetched_at)),
            })
        root[provider.key] = entry
        has_entries = True
    if not has_entries:
        return None
    return (json.dumps(root, separators=(",", ":")) + "\n").encode("ascii")


def error_text(error: BaseException) -> str:
    if isinstance(error, asyncio.TimeoutError):
        return "it took too long"
    return str(error).strip() or type(error).__name__


class Engine:
    """Polls the accounts and writes to the gadget while one is connected.
    Nothing is fetched while the gadget is away."""

    def __init__(self, providers: list):
        self.providers = providers
        self.client = None
        self.rx = None
        self.last_send = 0.0
        self.last_write_error = ""
        self.send_lock = asyncio.Lock()  # keeps the pieces of two messages apart
        self.tasks = set()

    async def send(self) -> None:
        client, rx = self.client, self.rx
        if client is None or not client.is_connected:
            return
        data = build_message(self.providers, time.time())
        if data is None:
            return
        async with self.send_lock:
            try:
                # The gadget puts the pieces back together up to the newline.
                for offset in range(0, len(data), CHUNK_BYTES):
                    await client.write_gatt_char(rx, data[offset:offset + CHUNK_BYTES],
                                                 response=True)
            except Exception as error:  # noqa: BLE001 - any failure: log it, try next tick
                text = error_text(error)
                if text != self.last_write_error:
                    self.last_write_error = text
                    log.info("Sending to the gadget failed: %s", text)
                return
        self.last_send = time.time()

    def start_poll(self, provider: Provider) -> None:
        provider.in_flight = True
        task = asyncio.ensure_future(self.poll(provider))
        self.tasks.add(task)
        task.add_done_callback(self.tasks.discard)

    async def poll(self, provider: Provider) -> None:
        try:
            result = await asyncio.to_thread(provider.fetch)
        except Exception as error:  # noqa: BLE001 - a bug, not a network problem
            result = FetchResult("failed", why="unexpected error: %s" % error_text(error))
        finally:
            provider.in_flight = False
        provider.apply(result, time.time())
        await self.send()

    async def serve(self, client, rx, disconnected: asyncio.Event) -> None:
        """Runs until the gadget goes away."""
        self.client, self.rx = client, rx
        self.last_send = 0.0
        self.last_write_error = ""
        try:
            while not disconnected.is_set() and client.is_connected:
                now = time.time()
                for provider in self.providers:
                    if not provider.in_flight and now >= provider.next_poll:
                        self.start_poll(provider)
                if now - self.last_send >= RESEND_SECONDS:
                    await self.send()
                try:
                    await asyncio.wait_for(disconnected.wait(), TICK_SECONDS)
                except asyncio.TimeoutError:
                    pass
        finally:
            self.client = self.rx = None


# ------------------------------------------------- Bluetooth link to the gadget

def is_gadget(device, advertisement) -> bool:
    uuids = [uuid.lower() for uuid in (advertisement.service_uuids or [])]
    return SERVICE_UUID in uuids or advertisement.local_name in (DEVICE_NAME, OLD_DEVICE_NAME)


async def run_link(engine: Engine) -> None:
    from bleak import BleakClient, BleakScanner

    announce_search = True
    last_problem = ""
    while True:
        if announce_search:
            log.info("Looking for the gadget")
            announce_search = False
        try:
            device = await BleakScanner.find_device_by_filter(is_gadget, timeout=20)
        except Exception as error:  # noqa: BLE001 - Bluetooth off, missing or not allowed
            problem = "Bluetooth is not available (%s); trying again" % error_text(error)
            if problem != last_problem:
                last_problem = problem
                log.info(problem)
            await asyncio.sleep(15)
            continue
        last_problem = ""
        if device is None:
            continue

        log.info("Found %s", device.name or "the gadget")
        loop = asyncio.get_running_loop()
        disconnected = asyncio.Event()

        def on_disconnect(_client) -> None:
            loop.call_soon_threadsafe(disconnected.set)

        served = False
        try:
            async with BleakClient(device, disconnected_callback=on_disconnect,
                                   timeout=20) as client:
                rx = client.services.get_characteristic(RX_UUID)
                if rx is None:
                    log.info("The gadget did not offer the expected characteristic")
                else:
                    log.info("Gadget connected")
                    served = True
                    await engine.serve(client, rx, disconnected)
        except Exception as error:  # noqa: BLE001 - connection trouble: start over
            if not served:
                log.info("Could not connect: %s", error_text(error))
        if served:
            log.info("Gadget disconnected; looking for it again")
        else:
            announce_search = True
        await asyncio.sleep(2)


# ------------------------------------------------------------------- Start

def default_data_dir() -> str:
    if os.name == "nt":
        base = os.environ.get("LOCALAPPDATA") or os.path.expanduser(r"~\AppData\Local")
        return os.path.join(base, "UsageBuddy")
    return os.path.join(os.path.expanduser("~"), ".local", "state", "usagebuddy")


def hold_single_instance_lock(folder: str):
    """Returns an open lock file, or None if another copy is already running."""
    handle = open(os.path.join(folder, "helper.lock"), "a+")
    try:
        if os.name == "nt":
            import msvcrt
            handle.seek(0)
            msvcrt.locking(handle.fileno(), msvcrt.LK_NBLCK, 1)
        else:
            import fcntl
            fcntl.flock(handle, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except OSError:
        handle.close()
        return None
    return handle


def setup_logging(log_file: Optional[str]) -> None:
    formatter = logging.Formatter("%(asctime)s %(message)s", "%Y-%m-%d %H:%M:%S")
    if log_file:
        handler = RotatingFileHandler(log_file, maxBytes=1_000_000, backupCount=1,
                                      encoding="utf-8")
    else:
        handler = logging.StreamHandler(sys.stdout)
    handler.setFormatter(formatter)
    root = logging.getLogger()
    root.addHandler(handler)
    root.setLevel(logging.WARNING)  # bleak's own warnings land in the same place
    log.setLevel(logging.INFO)


def describe(name: str, result: FetchResult) -> None:
    if result.kind == "ok":
        reading = result.reading
        print("%s: connected. Session %s, week %s." % (
            name, percent_text(reading.session), percent_text(reading.week)))
    elif result.kind == "no_login":
        print("%s: no sign-in found on this computer. Its page will stay in demo mode." % name)
    elif result.kind == "sign_in":
        print("%s: %s." % (name, result.why))
    else:
        print("%s: could not read usage right now (%s). The helper will keep trying."
              % (name, result.why))


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description="Usage Buddy helper")
    parser.add_argument("--once", action="store_true", help="print what it finds and quit")
    parser.add_argument("--version", action="store_true", help="print the version and quit")
    parser.add_argument("--background", action="store_true",
                        help="log to a file instead of the console, and refuse to run twice")
    parser.add_argument("--data-dir", default=None,
                        help="folder for the log and lock file (default: %s)" % default_data_dir())
    args = parser.parse_args(argv)

    if args.version:
        print(HELPER_VERSION)
        return 0
    if args.once:
        describe("Claude", fetch_claude())
        describe("OpenAI", fetch_codex())
        return 0

    lock = None
    if args.background:
        folder = args.data_dir or default_data_dir()
        os.makedirs(folder, exist_ok=True)
        setup_logging(os.path.join(folder, "UsageBuddy.log"))
        lock = hold_single_instance_lock(folder)
        if lock is None:
            log.info("Another copy of the helper is already running; this one stops")
            return 0
    else:
        setup_logging(None)

    log.info("UsageBuddy helper %s started", HELPER_VERSION)
    try:
        import bleak  # noqa: F401
    except ImportError:
        log.info("The bleak package is missing. Install it with: pip install bleak")
        return 1

    providers = make_providers()
    while True:
        try:
            asyncio.run(run_link(Engine(providers)))
        except KeyboardInterrupt:
            return 0
        except Exception:  # noqa: BLE001 - keep the helper alive; it has no window
            log.exception("The helper ran into a problem; starting again in 30 seconds")
            time.sleep(30)


if __name__ == "__main__":
    raise SystemExit(main())
