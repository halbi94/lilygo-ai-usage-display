#!/usr/bin/env python3
"""Offline tests for usagebuddy.py: parsing and the message to the gadget.

    python windows-helper/src/test_usagebuddy.py

Needs no Bluetooth, no network and no sign-in.
"""
import base64
import json
import os
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import usagebuddy as ub  # noqa: E402

NOW = 1796893115.0  # 2026-12-10 08:58:35 UTC


def fake_jwt(claims):
    def part(obj):
        return base64.urlsafe_b64encode(json.dumps(obj).encode()).rstrip(b"=").decode()
    return part({"alg": "none"}) + "." + part(claims) + ".sig"


class DateTests(unittest.TestCase):
    def test_forms(self):
        self.assertEqual(ub.parse_iso_date("2026-12-10T08:58:35Z"), NOW)
        self.assertEqual(ub.parse_iso_date("2026-12-10T08:58:35.123456Z"), NOW)
        self.assertEqual(ub.parse_iso_date("2026-12-10T09:58:35.5+01:00"), NOW)
        self.assertEqual(ub.parse_iso_date("2026-12-10T08:58:35"), NOW)  # no zone: UTC
        self.assertIsNone(ub.parse_iso_date(""))
        self.assertIsNone(ub.parse_iso_date(None))
        self.assertIsNone(ub.parse_iso_date("soon"))


class ClaudeTests(unittest.TestCase):
    def test_credentials_nested_and_flat(self):
        nested = ub.parse_claude_credentials(
            '{"claudeAiOauth":{"accessToken":"abc","expiresAt":1796900000000}}')
        self.assertEqual(nested.access, "abc")
        self.assertFalse(nested.expired(1796890000))
        self.assertTrue(nested.expired(1796899990))  # within the minute of slack
        flat = ub.parse_claude_credentials('{"accessToken":"xyz"}')
        self.assertEqual(flat.access, "xyz")
        self.assertFalse(flat.expired(NOW))
        self.assertIsNone(ub.parse_claude_credentials('{"claudeAiOauth":{}}'))
        self.assertIsNone(ub.parse_claude_credentials("not json"))

    def test_keychain_hex(self):
        self.assertEqual(ub.decode_keychain_output("7b2261223a317d\n"), '{"a":1}')
        self.assertEqual(ub.decode_keychain_output('{"a":1}\n'), '{"a":1}')

    def test_usage(self):
        body = json.dumps({
            "five_hour": {"utilization": 37.4, "resets_at": "2026-12-10T11:08:35.000Z"},
            "seven_day": {"utilization": 61.6, "resets_at": "2026-12-13T13:58:35Z"},
        })
        r = ub.parse_claude_usage(body, NOW)
        self.assertEqual((r.session, r.week), (37, 62))
        self.assertEqual(r.session_reset, int(NOW) + 2 * 3600 + 10 * 60)
        self.assertEqual(r.week_reset, int(NOW) + 3 * 86400 + 5 * 3600)

    def test_session_not_running(self):
        body = json.dumps({
            "five_hour": {"utilization": 80, "resets_at": "2026-12-10T08:00:00Z"},  # passed
            "seven_day": {"utilization": 10, "resets_at": None},
        })
        r = ub.parse_claude_usage(body, NOW)
        self.assertEqual((r.session, r.session_reset), (0, 0))
        self.assertEqual((r.week, r.week_reset), (10, 0))

    def test_no_windows(self):
        self.assertIsNone(ub.parse_claude_usage('{"five_hour":null,"seven_day":null}', NOW))
        self.assertIsNone(ub.parse_claude_usage("[]", NOW))


class CodexTests(unittest.TestCase):
    def test_auth(self):
        token = fake_jwt({"exp": 1796900000})
        auth = ub.parse_codex_auth(json.dumps(
            {"tokens": {"access_token": token, "account_id": "acc-1"}}))
        self.assertEqual(auth.account_id, "acc-1")
        self.assertEqual(auth.expires_at, 1796900000)
        self.assertTrue(auth.expired(1796899990))
        auth = ub.parse_codex_auth(json.dumps({"tokens": {"access_token": "opaque", "account_id": ""}}))
        self.assertIsNone(auth.account_id)
        self.assertIsNone(auth.expires_at)
        self.assertIsNone(ub.parse_codex_auth('{"OPENAI_API_KEY":"sk-x"}'))

    def test_usage_both_windows(self):
        body = json.dumps({"rate_limit": {
            "primary_window": {"used_percent": 12, "limit_window_seconds": 18000,
                               "reset_after_seconds": 600},
            "secondary_window": {"used_percent": 40.5, "limit_window_seconds": 604800,
                                 "reset_at": 1797400000},
        }})
        r = ub.parse_codex_usage(body, NOW)
        self.assertEqual((r.session, r.session_reset), (12, int(NOW + 600)))
        self.assertEqual((r.week, r.week_reset), (40, 1797400000))  # 40.5 rounds to even

    def test_weekly_only_plan_in_first_slot(self):
        body = json.dumps({"rate_limit": {
            "primary_window": {"used_percent": 7, "limit_window_seconds": 604800},
            "secondary_window": None,
        }})
        r = ub.parse_codex_usage(body, NOW)
        self.assertEqual((r.session, r.week, r.week_reset), (-1, 7, 0))

    def test_nothing_usable(self):
        self.assertIsNone(ub.parse_codex_usage('{"rate_limit":null}', NOW))
        self.assertIsNone(ub.parse_codex_usage(
            '{"rate_limit":{"primary_window":{"used_percent":5,"limit_window_seconds":60}}}', NOW))


class ResultTests(unittest.TestCase):
    def test_http_mapping(self):
        parse = ub.parse_claude_usage
        self.assertEqual(ub.answer_to_result(None, parse, NOW, "X").kind, "failed")
        self.assertEqual(ub.answer_to_result((401, b"", None), parse, NOW, "X").kind, "sign_in")
        slow = ub.answer_to_result((429, b"", "120"), parse, NOW, "X")
        self.assertEqual((slow.kind, slow.retry_after), ("failed", 120))
        self.assertEqual(ub.answer_to_result((200, b"{}", None), parse, NOW, "X").kind, "failed")

    def test_backoff(self):
        p = ub.Provider("c", "Claude", 180, lambda: None)
        p.apply(ub.FetchResult("failed", why="x"), NOW)
        self.assertEqual((p.status, p.next_poll), (ub.ST_UNAVAILABLE, NOW + 600))
        p.apply(ub.FetchResult("failed", why="x", retry_after=3000), NOW)
        self.assertEqual(p.next_poll, NOW + 3000)
        p.apply(ub.FetchResult("ok", reading=ub.Reading(5, 1, 6, 2, NOW)), NOW)
        p.apply(ub.FetchResult("failed", why="x"), NOW)
        self.assertEqual(p.status, ub.ST_LIVE)  # keeps showing the last numbers


class MessageTests(unittest.TestCase):
    def test_nothing_before_first_poll(self):
        self.assertIsNone(ub.build_message(ub.make_providers(), NOW))

    def test_message_matches_protocol(self):
        claude, openai = ub.make_providers()
        claude.apply(ub.FetchResult("ok", reading=ub.Reading(37, 1796900915, 62, 1797170315,
                                                             NOW - 5)), NOW)
        openai.apply(ub.FetchResult("no_login"), NOW)
        data = ub.build_message([claude, openai], NOW)
        self.assertTrue(data.endswith(b"\n"))
        self.assertEqual(json.loads(data), {
            "v": 1, "now": 1796893115,
            "c": {"st": 1, "s": 37, "sr": 1796900915, "w": 62, "wr": 1797170315, "a": 5},
            "o": {"st": 0},
        })

    def test_send_test_tool_agrees(self):
        """tools/send_test.py builds the same kind of message."""
        tools = os.path.join(os.path.dirname(__file__), "..", "..", "tools")
        sys.path.insert(0, os.path.abspath(tools))
        import send_test
        sample = json.loads(send_test.build_message("37,62", "none", now=int(NOW)))
        claude, openai = ub.make_providers()
        c = sample["c"]
        claude.apply(ub.FetchResult("ok", reading=ub.Reading(c["s"], c["sr"], c["w"], c["wr"],
                                                             NOW)), NOW)
        openai.apply(ub.FetchResult("no_login"), NOW)
        self.assertEqual(json.loads(ub.build_message([claude, openai], NOW)), sample)


class UuidTests(unittest.TestCase):
    def test_uuids_match_firmware(self):
        config = os.path.join(os.path.dirname(__file__), "..", "..", "firmware", "src", "config.h")
        with open(config, encoding="utf-8") as handle:
            original = handle.read()
        text = original.lower()
        self.assertIn(ub.SERVICE_UUID, text)
        self.assertIn(ub.RX_UUID, text)
        self.assertIn('#define DEVICE_NAME "%s"' % ub.DEVICE_NAME, original)


if __name__ == "__main__":
    unittest.main(verbosity=1)
