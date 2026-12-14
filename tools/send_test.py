#!/usr/bin/env python3
"""Send test numbers to a Usage Buddy over Bluetooth.

Lets you check the gadget from any computer with Bluetooth (Mac, Windows or
Linux) without installing the Mac helper.

    pip install bleak
    python3 send_test.py                              # numbers on both pages
    python3 send_test.py --claude 37,62 --openai none # OpenAI page stays in demo
    python3 send_test.py --claude 95,80 --keep        # stay connected, resend every 30 s

Values for --claude and --openai:
    S,W      session and week percent, e.g. 37,62  (use x for "no such window": x,34)
    none     no sign-in on the computer: the page shows demo numbers
    signin   sign-in expired
    off      say nothing about this account

On a Mac, the first run asks whether your terminal may use Bluetooth.
"""
import argparse
import asyncio
import json
import time

SERVICE_UUID = "a3c10001-cc9c-40ae-bc85-ab6bd2250827"
RX_UUID = "a3c10002-cc9c-40ae-bc85-ab6bd2250827"


def provider_entry(spec, now, session_left, week_left):
    """Builds one account's part of the message, or None to leave it out."""
    spec = spec.strip().lower()
    if spec == "off":
        return None
    if spec == "none":
        return {"st": 0}
    if spec == "signin":
        return {"st": 2}
    session_text, week_text = spec.split(",")
    session = -1 if session_text == "x" else int(session_text)
    week = -1 if week_text == "x" else int(week_text)
    return {
        "st": 1,
        "s": session,
        "sr": now + session_left if session >= 0 else 0,
        "w": week,
        "wr": now + week_left if week >= 0 else 0,
        "a": 0,
    }


def build_message(claude, openai, now=None):
    """The same one-line JSON message the Mac helper sends."""
    now = int(time.time()) if now is None else now
    root = {"v": 1, "now": now}
    c = provider_entry(claude, now, 2 * 3600 + 10 * 60, 3 * 86400 + 5 * 3600)
    o = provider_entry(openai, now, 4 * 3600 + 25 * 60, 6 * 86400 + 2 * 3600)
    if c is not None:
        root["c"] = c
    if o is not None:
        root["o"] = o
    return (json.dumps(root, separators=(",", ":")) + "\n").encode()


async def run(args):
    from bleak import BleakClient, BleakScanner

    print("Looking for the gadget (15 s)...")
    device = await BleakScanner.find_device_by_filter(
        lambda d, ad: SERVICE_UUID in [u.lower() for u in (ad.service_uuids or [])],
        timeout=15,
    )
    if device is None:
        print("Not found. Is it switched on, awake, and not connected to another computer?")
        return 1

    async with BleakClient(device) as client:
        print("Connected to", device.name or device.address)
        while True:
            data = build_message(args.claude, args.openai)
            for i in range(0, len(data), 100):
                await client.write_gatt_char(RX_UUID, data[i:i + 100], response=True)
            print("Sent:", data.decode().strip())
            if not args.keep:
                break
            await asyncio.sleep(30)
    return 0


def main():
    parser = argparse.ArgumentParser(description="Send test numbers to a Usage Buddy.")
    parser.add_argument("--claude", default="37,62", help="S,W | none | signin | off (default 37,62)")
    parser.add_argument("--openai", default="12,40", help="S,W | none | signin | off (default 12,40)")
    parser.add_argument("--keep", action="store_true", help="stay connected and resend every 30 s")
    parser.add_argument("--print", action="store_true", dest="print_only",
                        help="print the message and quit, without Bluetooth")
    args = parser.parse_args()
    if args.print_only:
        print(build_message(args.claude, args.openai).decode().strip())
        return 0
    return asyncio.run(run(args))


if __name__ == "__main__":
    raise SystemExit(main())
