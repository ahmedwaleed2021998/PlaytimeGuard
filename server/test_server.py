"""
اختبارات تكامل لسيرفر Playtime Guard (PS4) باستخدام Flask test client و قاعدة بيانات مؤقتة.

التشغيل من جذر المشروع:
    python server/test_server.py
"""
import json
import os
import sys
import tempfile
import time
import unittest
from datetime import datetime
from zoneinfo import ZoneInfo

_TMP_DIR = tempfile.mkdtemp(prefix="pg_server_test_")
os.environ["DB_PATH"] = os.path.join(_TMP_DIR, "test.db")
os.environ["ADMIN_PIN"] = "1234"
os.environ["FIXED_GRACE_SECONDS"] = "5"

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import app as server  # noqa: E402


def ps_status(state="idle", remaining=0, game=False):
    return {
        "state": state,
        "mode": "session",
        "scope": "session",
        "remainingSeconds": remaining,
        "limitSeconds": 1800,
        "gameRunning": game,
        "gameActive": game,
        "gameTitleId": "CUSA00001" if game else "",
        "lastError": "",
        "autorunEnabled": True,
        "remoteAgent": True,
    }


class PlaytimeGuardServerTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        server.app.config["TESTING"] = True
        cls.client = server.app.test_client()
        cls.token = None
        cls.ps = {}

    # -- helpers ---------------------------------------------------------
    def call(self, method, path, body=None, token=None):
        headers = {}
        if token:
            headers["Authorization"] = "Bearer " + token
        resp = self.client.open(path, method=method, json=body, headers=headers)
        data = resp.get_json(silent=True)
        if data is None:
            data = {}
        return resp.status_code, data

    def admin(self, method, path, body=None):
        return self.call(method, path, body, token=self.token)

    def raw_db(self, sql, params=()):
        with server.DB_LOCK:
            conn = server.connect_db()
            try:
                cur = conn.execute(sql, params)
                conn.commit()
                return cur.fetchall()
            finally:
                conn.close()

    def register_ps(self, key, name):
        status, r = self.call(
            "POST", "/api/ps/register", {"device_key": key, "name": name, "version": "test"}
        )
        self.assertEqual(status, 200, r)
        self.ps[key] = {"id": r["device_id"], "token": r["token"], "name": name}
        return self.ps[key]

    def poll(self, key, status="idle", remaining=0, acks=None, results=None, game=False):
        st, r = self.call(
            "POST",
            "/api/ps/poll",
            {
                "token": self.ps[key]["token"],
                "status": ps_status(status, remaining, game),
                "acks": acks or [],
                "results": results or [],
            },
        )
        self.assertEqual(st, 200, r)
        return r

    def ack_ok(self, key, cmd, status="running", remaining=1800, game=True):
        return self.poll(
            key,
            status=status,
            remaining=remaining,
            acks=[cmd["id"]],
            results=[{"id": cmd["id"], "ok": True}],
            game=game,
        )

    def ack_error(self, key, cmd, error, status="running", remaining=1800, game=True):
        return self.poll(
            key,
            status=status,
            remaining=remaining,
            acks=[cmd["id"]],
            results=[{"id": cmd["id"], "ok": False, "error": error}],
            game=game,
        )

    def overview(self):
        st, o = self.admin("GET", "/api/admin/overview")
        self.assertEqual(st, 200, o)
        return o

    def device(self, key):
        o = self.overview()
        return [d for d in o["devices"] if d["id"] == self.ps[key]["id"]][0]

    def start_session(self, key, minutes, customer=""):
        st, r = self.admin(
            "POST",
            "/api/admin/sessions/start",
            {
                "device_id": self.ps[key]["id"],
                "customer_name": customer,
                "duration_min": minutes,
            },
        )
        self.assertEqual(st, 200, r)
        return r

    def finish_session(self, key, sid, action="none"):
        st, r = self.admin("POST", "/api/admin/sessions/%d/stop" % sid, {"action": action})
        self.assertEqual(st, 200, r)
        return r

    # -- tests -----------------------------------------------------------
    def test_full_flow(self):
        # health + login
        st, h = self.call("GET", "/api/health")
        self.assertEqual(st, 200)
        self.assertTrue(h["ok"])
        st, r = self.call("POST", "/api/admin/login", {"pin": "0000"})
        self.assertEqual(st, 401)
        st, r = self.call("POST", "/api/admin/login", {"pin": "1234"})
        self.assertEqual(st, 200)
        self.token = r["token"]
        self.assertEqual(r["shop_name"], "Playtime Guard")

        # 3 PS4 consoles register; registration is idempotent
        a = self.register_ps("ps4-test-0001", "PS4 1")
        b = self.register_ps("ps4-test-0002", "PS4 2")
        c = self.register_ps("ps4-test-0003", "PS4 3")
        self.assertNotEqual(a["token"], b["token"])
        st, r = self.call("POST", "/api/ps/register", {"device_key": "ps4-test-0001", "name": "ignored"})
        self.assertEqual(st, 200)
        self.assertEqual(r["token"], a["token"])
        self.assertEqual(r["name"], "PS4 1")
        self.assertEqual(r["poll_interval"], server.POLL_INTERVAL)
        o = self.overview()
        self.assertEqual(len(o["devices"]), 3)
        self.assertTrue(all(d["online"] for d in o["devices"]))
        self.assertEqual(o["totals"]["total_devices"], 3)
        self.assertEqual(o["totals"]["online_devices"], 3)

        # idle poll: no commands, config returned
        p = self.poll("ps4-test-0001")
        self.assertEqual(p["commands"], [])
        self.assertEqual(p["device"]["name"], "PS4 1")
        self.assertIn("power_action", p["config"])

        # start 30 min at 10 EGP/h = 5 EGP
        r = self.start_session("ps4-test-0001", 30, "أحمد")
        sid = r["session"]["id"]
        self.assertAlmostEqual(r["session"]["amount"], 5.0, places=2)
        st, r2 = self.admin(
            "POST", "/api/admin/sessions/start",
            {"device_id": a["id"], "duration_min": 30},
        )
        self.assertEqual(st, 409)

        p = self.poll("ps4-test-0001")
        self.assertEqual([x["type"] for x in p["commands"]], ["start"])
        start_cmd = p["commands"][0]
        self.assertEqual(start_cmd["minutes"], 30)
        p = self.poll("ps4-test-0001")
        self.assertEqual(len(p["commands"]), 1)  # not acked yet: redelivered
        p = self.ack_ok("ps4-test-0001", start_cmd, status="running", remaining=1800)
        self.assertEqual(p["commands"], [])
        d = self.device("ps4-test-0001")
        self.assertEqual(d["ps_state"], "running")
        self.assertEqual(d["session"]["id"], sid)
        self.assertGreater(d["session"]["remaining_seconds"], 1700)

        # extend +30 -> 10 EGP, then PS4 rejects -> rollback to 5 EGP / 30 min
        st, r = self.admin("POST", "/api/admin/sessions/%d/extend" % sid, {"minutes": 30})
        self.assertEqual(st, 200, r)
        self.assertAlmostEqual(r["session"]["amount"], 10.0, places=2)
        p = self.poll("ps4-test-0001", status="running", remaining=3600)
        self.assertEqual([x["type"] for x in p["commands"]], ["extend"])
        ext_cmd = p["commands"][0]
        self.assertEqual(ext_cmd["session_id"], sid)
        self.ack_error("ps4-test-0001", ext_cmd, "No active timer to extend.")
        d = self.device("ps4-test-0001")
        self.assertAlmostEqual(d["session"]["amount"], 5.0, places=2)
        self.assertLessEqual(d["session"]["remaining_seconds"], 1800)
        self.assertGreater(d["session"]["remaining_seconds"], 1700)

        # extend +15 accepted -> 7.5 EGP
        st, r = self.admin("POST", "/api/admin/sessions/%d/extend" % sid, {"minutes": 15})
        self.assertEqual(st, 200, r)
        p = self.poll("ps4-test-0001", status="running", remaining=2700)
        ext_ok = [x for x in p["commands"] if x["type"] == "extend"][0]
        self.ack_ok("ps4-test-0001", ext_ok, remaining=2700)
        d = self.device("ps4-test-0001")
        self.assertAlmostEqual(d["session"]["amount"], 7.5, places=2)
        self.assertGreater(d["session"]["remaining_seconds"], 2600)

        # message command + ack
        st, _ = self.admin(
            "POST", "/api/admin/devices/%d/command" % a["id"],
            {"type": "message", "text": "فاضل 5 دقايق"},
        )
        self.assertEqual(st, 200)
        p = self.poll("ps4-test-0001", status="running", remaining=2600)
        msg = [x for x in p["commands"] if x["type"] == "message"][0]
        self.assertEqual(msg["text"], "فاضل 5 دقايق")
        self.ack_ok("ps4-test-0001", msg, remaining=2600)
        p = self.poll("ps4-test-0001", status="running", remaining=2600)
        self.assertFalse(any(x["type"] == "message" for x in p["commands"]))

        # stop session with rest_mode -> cancel + action sent once, session paid in full
        r = self.finish_session("ps4-test-0001", sid, "rest_mode")
        self.assertEqual(r["session"]["status"], "finished")
        self.assertAlmostEqual(r["session"]["amount"], 7.5, places=2)
        p = self.poll("ps4-test-0001", status="running", remaining=2500)
        types = [x["type"] for x in p["commands"]]
        self.assertEqual(types, ["cancel", "action"])
        cancel_cmd = p["commands"][0]
        action_cmd = p["commands"][1]
        self.assertEqual(action_cmd["action"], "rest_mode")
        p = self.poll(
            "ps4-test-0001", status="idle",
            acks=[cancel_cmd["id"]], results=[{"id": cancel_cmd["id"], "ok": True}],
        )
        self.assertFalse(any(x["type"] == "action" for x in p["commands"]))
        self.assertEqual(p["commands"], [])
        o = self.overview()
        self.assertEqual(o["totals"]["today_sessions"], 1)
        self.assertAlmostEqual(o["totals"]["today"], 7.5, places=2)
        self.assertIsNone(self.device("ps4-test-0001")["session"])

        # failed start command cancels the session automatically
        r = self.start_session("ps4-test-0002", 30)
        sid_b = r["session"]["id"]
        p = self.poll("ps4-test-0002")
        start_b = p["commands"][0]
        self.ack_error("ps4-test-0002", start_b, "Parental PIN required.", status="idle", remaining=0, game=False)
        o = self.overview()
        self.assertIsNone(self.device("ps4-test-0002")["session"])
        self.assertEqual(o["totals"]["today_sessions"], 1)
        rows = self.raw_db("SELECT status, amount FROM sessions WHERE id=?", (sid_b,))
        self.assertEqual(rows[0]["status"], "cancelled")
        self.assertEqual(rows[0]["amount"], 0.0)

        # extend failure rollback + manual action turn_off dispatched only once
        r = self.start_session("ps4-test-0003", 30)
        sid_c = r["session"]["id"]
        p = self.poll("ps4-test-0003")
        self.ack_ok("ps4-test-0003", p["commands"][0], remaining=1800)
        st, r = self.admin("POST", "/api/admin/sessions/%d/extend" % sid_c, {"minutes": 30})
        self.assertEqual(st, 200)
        self.assertAlmostEqual(r["session"]["amount"], 10.0, places=2)
        p = self.poll("ps4-test-0003", status="running", remaining=2700)
        ext_c = [x for x in p["commands"] if x["type"] == "extend"][0]
        self.ack_error("ps4-test-0003", ext_c, "No active timer to extend.", remaining=1700)
        d_c = self.device("ps4-test-0003")
        self.assertAlmostEqual(d_c["session"]["amount"], 5.0, places=2)
        self.assertLessEqual(d_c["session"]["remaining_seconds"], 1800)

        # stop with turn_off: action is reported once; second poll has no action repeat
        self.finish_session("ps4-test-0003", sid_c, "turn_off")
        p = self.poll("ps4-test-0003", status="running", remaining=1600)
        types = [x["type"] for x in p["commands"]]
        self.assertEqual(types, ["cancel", "action"])
        self.assertEqual(p["commands"][1]["action"], "turn_off")
        p = self.poll("ps4-test-0003", status="running", remaining=1600)
        self.assertFalse(any(x["type"] == "action" for x in p["commands"]))

        # stale start command expires -> session cancelled and command not delivered
        r = self.start_session("ps4-test-0002", 30)
        sid_stale = r["session"]["id"]
        p = self.poll("ps4-test-0002")
        stale_cmd = p["commands"][0]
        self.raw_db("UPDATE commands SET created_at=created_at-1000 WHERE id=?", (stale_cmd["id"],))
        p = self.poll("ps4-test-0002")
        self.assertEqual(p["commands"], [])
        self.assertIsNone(self.device("ps4-test-0002")["session"])
        row = self.raw_db("SELECT status FROM sessions WHERE id=?", (sid_stale,))[0]
        self.assertEqual(row["status"], "cancelled")
        row = self.raw_db("SELECT ack_at, result FROM commands WHERE id=?", (stale_cmd["id"],))[0]
        self.assertIsNotNone(row["ack_at"])
        self.assertEqual(row["result"], "expired")

        # stale extend command expires -> time and money rolled back
        r = self.start_session("ps4-test-0002", 30)
        sid_stale2 = r["session"]["id"]
        p = self.poll("ps4-test-0002")
        self.ack_ok("ps4-test-0002", p["commands"][0], remaining=1800)
        st, _ = self.admin("POST", "/api/admin/sessions/%d/extend" % sid_stale2, {"minutes": 60})
        self.assertEqual(st, 200)
        self.assertAlmostEqual(self.device("ps4-test-0002")["session"]["amount"], 15.0, places=2)
        p = self.poll("ps4-test-0002", status="running", remaining=3000)
        ext_se = [x for x in p["commands"] if x["type"] == "extend"][0]
        self.raw_db("UPDATE commands SET created_at=created_at-1000 WHERE id=?", (ext_se["id"],))
        p = self.poll("ps4-test-0002", status="running", remaining=1800)
        self.assertFalse(any(x["type"] == "extend" for x in p["commands"]))
        d = self.device("ps4-test-0002")
        self.assertAlmostEqual(d["session"]["amount"], 5.0, places=2)
        self.assertLessEqual(d["session"]["remaining_seconds"], 1800)
        self.finish_session("ps4-test-0002", sid_stale2, "none")
        p = self.poll("ps4-test-0002", status="running", remaining=1700)
        for cmd in p["commands"]:
            self.poll("ps4-test-0002", status="idle", acks=[cmd["id"]], results=[{"id": cmd["id"], "ok": True}])

        # offline device refuses new session until next poll refreshes last_seen
        self.raw_db("UPDATE devices SET last_seen=last_seen-1000 WHERE id=?", (b["id"],))
        st, r = self.admin("POST", "/api/admin/sessions/start", {"device_id": b["id"], "duration_min": 30})
        self.assertEqual(st, 409)
        self.poll("ps4-test-0002")
        r = self.start_session("ps4-test-0002", 30)
        self.assertEqual(r["session"]["duration_min"], 30)
        self.finish_session("ps4-test-0002", r["session"]["id"], "none")
        p = self.poll("ps4-test-0002", status="idle")
        for cmd in p["commands"]:
            self.poll("ps4-test-0002", status="idle", acks=[cmd["id"]], results=[{"id": cmd["id"], "ok": True}])

        # settings + rename
        st, r = self.admin(
            "PUT", "/api/admin/settings",
            {
                "hourly_rate": 12.5, "shop_name": "سايبر التجربة", "currency": "ج.م",
                "power_action": "rest_mode", "close_game": True, "start_with_system": True,
            },
        )
        self.assertEqual(st, 200, r)
        self.assertEqual(r["settings"]["hourly_rate"], 12.5)
        self.assertEqual(r["settings"]["shop_name"], "سايبر التجربة")
        self.assertEqual(r["settings"]["power_action"], "rest_mode")
        st, r = self.admin("PUT", "/api/admin/settings", {"hourly_rate": -5})
        self.assertEqual(st, 400)
        st, r = self.admin("PUT", "/api/admin/settings", {"power_action": "bogus"})
        self.assertEqual(st, 400)
        st, _ = self.admin("POST", "/api/admin/devices/%d/rename" % a["id"], {"name": "جهاز 1"})
        self.assertEqual(st, 200)
        self.assertEqual(self.device("ps4-test-0001")["name"], "جهاز 1")
        p = self.poll("ps4-test-0001")
        self.assertEqual(p["config"]["power_action"], "rest_mode")
        self.assertEqual(p["config"]["shop_name"], "سايبر التجربة")

        # new rate applies to next session: 60 min * 12.5 = 12.5
        r = self.start_session("ps4-test-0001", 60, "محمود")
        sid_d = r["session"]["id"]
        self.assertAlmostEqual(r["session"]["amount"], 12.5, places=2)
        p = self.poll("ps4-test-0001", status="running", remaining=3600)
        self.ack_ok("ps4-test-0001", p["commands"][0], remaining=3600)
        p = self.poll("ps4-test-0001", status="running", remaining=3500)
        self.assertEqual(p["commands"], [])

        # auto-finish expired session (reaper / request-time safety net)
        before = self.overview()
        count_before = before["totals"]["today_sessions"]
        now = time.time()
        self.raw_db(
            "UPDATE sessions SET start_at=?, end_at=?, stopped_at=NULL, status='active', "
            "amount=12.5 WHERE id=?",
            (now - 3620, now - 20, sid_d),
        )
        o = self.overview()
        self.assertEqual(o["totals"]["today_sessions"], count_before + 1)
        self.assertIsNone(self.device("ps4-test-0001")["session"])
        row = self.raw_db("SELECT status, minutes_used, stopped_at FROM sessions WHERE id=?", (sid_d,))[0]
        self.assertEqual(row["status"], "finished")
        self.assertEqual(row["minutes_used"], 60)
        self.assertAlmostEqual(row["stopped_at"], now - 20, delta=5)
        # next poll sees idle with no active session and does not re-create anything
        p = self.poll("ps4-test-0001", status="idle")
        for cmd in p["commands"]:
            self.poll(
                "ps4-test-0001", status="idle",
                acks=[cmd["id"]], results=[{"id": cmd["id"], "ok": True}],
            )

        # stats + history + date filter
        st, stats = self.admin("GET", "/api/admin/stats?days=7")
        self.assertEqual(st, 200, stats)
        self.assertEqual(len(stats["daily"]), 7)
        st, sessions = self.admin("GET", "/api/admin/sessions?limit=100")
        self.assertEqual(st, 200, sessions)
        finished = [s for s in sessions["sessions"] if s["status"] == "finished"]
        self.assertGreaterEqual(len(finished), 4)
        self.assertEqual(stats["totals"]["sessions"], len(finished))
        self.assertAlmostEqual(stats["totals"]["revenue"], sum(s["amount"] for s in finished), places=1)
        self.assertEqual(sum(x["sessions"] for x in stats["daily"]), len(finished))
        self.assertIn("device_name", sessions["sessions"][0])
        today_cairo = datetime.fromtimestamp(time.time(), ZoneInfo("Africa/Cairo")).strftime("%Y-%m-%d")
        st, filtered = self.admin("GET", "/api/admin/sessions?date=" + today_cairo)
        self.assertEqual(st, 200)
        self.assertGreaterEqual(len(filtered["sessions"]), len(finished))
        st, _ = self.admin("GET", "/api/admin/sessions?date=2026-13-99")
        self.assertEqual(st, 400)

        # ---- feature checks: overview extras, search, customers, CSV, backup ----
        o = self.overview()
        self.assertIn("today_minutes", o["totals"])
        self.assertGreater(o["totals"]["today_minutes"], 0)
        recent_names = [c["name"] for c in o["recent_customers"]]
        self.assertIn("أحمد", recent_names)
        self.assertIn("محمود", recent_names)
        d1 = self.device("ps4-test-0001")
        self.assertIsNotNone(d1["last_session"])
        self.assertIn("duration_min", d1["last_session"])

        st, filtered = self.admin("GET", "/api/admin/sessions?q=" + "أحمد")
        self.assertEqual(st, 200, filtered)
        self.assertTrue(filtered["sessions"])
        self.assertTrue(all(s["customer_name"] == "أحمد" for s in filtered["sessions"]))
        st, by_dev = self.admin(
            "GET", "/api/admin/sessions?device_id=%d" % a["id"]
        )
        self.assertEqual(st, 200, by_dev)
        self.assertTrue(by_dev["sessions"])
        self.assertTrue(all(s["device_id"] == a["id"] for s in by_dev["sessions"]))
        st, ranged = self.admin(
            "GET", "/api/admin/sessions?from=%s&to=%s" % (today_cairo, today_cairo)
        )
        self.assertEqual(st, 200, ranged)
        self.assertGreaterEqual(len(ranged["sessions"]), len(filtered["sessions"]))
        st, _ = self.admin("GET", "/api/admin/sessions?from=bad-date")
        self.assertEqual(st, 400)
        st, _ = self.admin("GET", "/api/admin/sessions?device_id=abc")
        self.assertEqual(st, 400)

        st, customers = self.admin("GET", "/api/admin/customers")
        self.assertEqual(st, 200, customers)
        by_name = {c["name"]: c for c in customers["customers"]}
        self.assertIn("أحمد", by_name)
        self.assertIn("محمود", by_name)
        self.assertAlmostEqual(by_name["أحمد"]["total_spent"], 7.5, places=2)
        self.assertGreaterEqual(by_name["محمود"]["sessions"], 1)
        self.assertIn("last_visit", by_name["أحمد"])
        st, searched = self.admin("GET", "/api/admin/customers?q=" + "محمود")
        self.assertEqual(st, 200, searched)
        self.assertEqual([c["name"] for c in searched["customers"]], ["محمود"])

        st, stats2 = self.admin("GET", "/api/admin/stats?days=30")
        self.assertEqual(st, 200, stats2)
        self.assertEqual(len(stats2["peak_hours"]), 24)
        self.assertGreater(sum(stats2["peak_hours"]), 0)
        self.assertGreater(stats2["totals"]["minutes"], 0)
        self.assertTrue(any(d["minutes"] > 0 for d in stats2["daily"]))
        self.assertTrue(any(c["name"] == "محمود" for c in stats2["by_customer"]))

        csv_resp = self.client.get(
            "/api/admin/sessions.csv", headers={"Authorization": "Bearer " + self.token}
        )
        self.assertEqual(csv_resp.status_code, 200)
        self.assertIn("text/csv", csv_resp.headers.get("Content-Type", ""))
        self.assertTrue(csv_resp.data.startswith(b"\xef\xbb\xbf"))
        csv_text = csv_resp.data.decode("utf-8-sig")
        self.assertIn("رقم الجلسة", csv_text)
        self.assertIn("أحمد", csv_text)
        self.assertIn("attachment", csv_resp.headers.get("Content-Disposition", ""))

        backup_resp = self.client.get(
            "/api/admin/backup", headers={"Authorization": "Bearer " + self.token}
        )
        self.assertEqual(backup_resp.status_code, 200)
        backup = json.loads(backup_resp.data.decode("utf-8"))
        self.assertEqual(backup["app"], "Playtime Guard")
        self.assertEqual(len(backup["devices"]), 3)
        self.assertTrue(backup["sessions"])
        self.assertNotIn("pin_hash", backup["settings"])
        self.assertNotIn("agent_token", backup["devices"][0])
        st, _ = self.call("GET", "/api/admin/backup")
        self.assertEqual(st, 401)

        # close_game device command (quick "close running game" button)
        self.poll("ps4-test-0001", status="idle")
        st, _ = self.admin(
            "POST", "/api/admin/devices/%d/command" % a["id"], {"type": "close_game"}
        )
        self.assertEqual(st, 200)
        p = self.poll("ps4-test-0001", status="idle")
        close_cmd = [x for x in p["commands"] if x["type"] == "close_game"][0]
        self.ack_ok("ps4-test-0001", close_cmd, status="idle", remaining=0, game=False)

        # customer phone stored on session + aggregated in customers
        self.poll("ps4-test-0001", status="idle")
        st, r = self.admin(
            "POST",
            "/api/admin/sessions/start",
            {
                "device_id": a["id"],
                "customer_name": "سارة",
                "customer_phone": "01000000000",
                "duration_min": 30,
            },
        )
        self.assertEqual(st, 200, r)
        self.assertEqual(r["session"]["customer_phone"], "01000000000")
        sid_sara = r["session"]["id"]
        p = self.poll("ps4-test-0001", status="idle")
        self.ack_ok("ps4-test-0001", p["commands"][0], status="running", remaining=1800)
        self.finish_session("ps4-test-0001", sid_sara, "none")
        p = self.poll("ps4-test-0001", status="idle")
        for cmd in p["commands"]:
            self.poll(
                "ps4-test-0001", status="idle",
                acks=[cmd["id"]], results=[{"id": cmd["id"], "ok": True}],
            )
        st, customers = self.admin("GET", "/api/admin/customers")
        by_name = {c["name"]: c for c in customers["customers"]}
        self.assertEqual(by_name["سارة"]["phone"], "01000000000")
        self.assertAlmostEqual(by_name["سارة"]["total_spent"], 6.25, places=2)
        st, searched = self.admin("GET", "/api/admin/customers?q=01000000000")
        self.assertEqual([c["name"] for c in searched["customers"]], ["سارة"])

        # change PIN: current token stays valid, old PIN rejected, new PIN works
        st, _ = self.admin("POST", "/api/admin/change-pin", {"current_pin": "0000", "new_pin": "5678"})
        self.assertEqual(st, 400)
        st, _ = self.admin("POST", "/api/admin/change-pin", {"current_pin": "1234", "new_pin": "5678"})
        self.assertEqual(st, 200)
        st, _ = self.call("POST", "/api/admin/login", {"pin": "1234"})
        self.assertEqual(st, 401)
        st, r = self.call("POST", "/api/admin/login", {"pin": "5678"})
        self.assertEqual(st, 200)
        new_token = r["token"]
        st, _ = self.admin("GET", "/api/admin/overview")
        self.assertEqual(st, 200)
        st, _ = self.admin("POST", "/api/admin/logout")
        self.assertEqual(st, 200)
        st, _ = self.admin("GET", "/api/admin/overview")
        self.assertEqual(st, 401)
        st, _ = self.call("GET", "/api/admin/overview", token=new_token)
        self.assertEqual(st, 200)
        st, _ = self.call("POST", "/api/admin/logout", token=new_token)
        self.assertEqual(st, 200)

    def test_zy_unacked_start_safety(self):
        # Log in with the PIN set by test_full_flow.
        st, r = self.call("POST", "/api/admin/login", {"pin": "5678"})
        self.assertEqual(st, 200, r)
        self.token = r["token"]
        dev = self.ps["ps4-test-0001"]
        self.poll("ps4-test-0001", status="idle")

        # A session whose start command was never acknowledged must not be charged by the reaper.
        r = self.start_session("ps4-test-0001", 1)
        sid = r["session"]["id"]
        expected_amount = r["session"]["amount"]
        p = self.poll("ps4-test-0001", status="idle")
        self.assertEqual([x["type"] for x in p["commands"]], ["start"])
        start_cmd = p["commands"][0]
        now = time.time()
        self.raw_db(
            "UPDATE sessions SET start_at=?, end_at=? WHERE id=?",
            (now - 80, now - 20, sid),
        )
        o = self.overview()
        self.assertIsNotNone(self.device("ps4-test-0001")["session"])
        row = self.raw_db("SELECT status, amount FROM sessions WHERE id=?", (sid,))[0]
        self.assertEqual(row["status"], "active")
        self.assertAlmostEqual(row["amount"], expected_amount, places=2)

        # Once the unacknowledged start command goes stale, the session is cancelled for free.
        self.raw_db(
            "UPDATE commands SET created_at=created_at-1000 WHERE id=?",
            (start_cmd["id"],),
        )
        p = self.poll("ps4-test-0001", status="idle")
        self.assertEqual(p["commands"], [])
        self.assertIsNone(self.device("ps4-test-0001")["session"])
        row = self.raw_db("SELECT status, amount FROM sessions WHERE id=?", (sid,))[0]
        self.assertEqual(row["status"], "cancelled")
        self.assertEqual(row["amount"], 0.0)
        cmd = self.raw_db("SELECT ack_at, result FROM commands WHERE id=?", (start_cmd["id"],))[0]
        self.assertIsNotNone(cmd["ack_at"])
        self.assertEqual(cmd["result"], "expired")

        # Manual stop before the start command is acknowledged cancels for free
        # and withdraws the pending start command so no timer starts later.
        r = self.start_session("ps4-test-0001", 30)
        sid2 = r["session"]["id"]
        p = self.poll("ps4-test-0001", status="idle")
        start2 = p["commands"][0]
        self.assertEqual(start2["type"], "start")
        r = self.finish_session("ps4-test-0001", sid2, "none")
        self.assertEqual(r["session"]["status"], "cancelled")
        self.assertEqual(r["session"]["amount"], 0.0)
        cmd = self.raw_db("SELECT ack_at, result FROM commands WHERE id=?", (start2["id"],))[0]
        self.assertIsNotNone(cmd["ack_at"])
        self.assertEqual(cmd["result"], "cancelled")
        p = self.poll("ps4-test-0001", status="idle")
        self.assertEqual([x["type"] for x in p["commands"]], ["cancel"])
        cancel_cmd = p["commands"][0]
        p = self.poll(
            "ps4-test-0001", status="idle",
            acks=[cancel_cmd["id"]], results=[{"id": cancel_cmd["id"], "ok": True}],
        )
        self.assertEqual(p["commands"], [])

        # A failed extend that is acknowledged after the session was stopped is
        # still rolled back from the finished session's amount.
        # Current hourly rate is 12.5, so 30 min = 6.25 and +30 min = 12.5.
        r = self.start_session("ps4-test-0001", 30)
        sid3 = r["session"]["id"]
        self.assertAlmostEqual(r["session"]["amount"], 6.25, places=2)
        p = self.poll("ps4-test-0001", status="idle")
        self.ack_ok("ps4-test-0001", p["commands"][0], status="running", remaining=1800)
        st, r = self.admin("POST", "/api/admin/sessions/%d/extend" % sid3, {"minutes": 30})
        self.assertEqual(st, 200, r)
        self.assertAlmostEqual(r["session"]["amount"], 12.5, places=2)
        p = self.poll("ps4-test-0001", status="running", remaining=3600)
        ext_cmd = [x for x in p["commands"] if x["type"] == "extend"][0]
        r = self.finish_session("ps4-test-0001", sid3, "none")
        self.assertEqual(r["session"]["status"], "finished")
        self.assertAlmostEqual(r["session"]["amount"], 12.5, places=2)
        self.ack_error("ps4-test-0001", ext_cmd, "No active timer to extend.", status="running", remaining=1700)
        row = self.raw_db("SELECT status, amount FROM sessions WHERE id=?", (sid3,))[0]
        self.assertEqual(row["status"], "finished")
        self.assertAlmostEqual(row["amount"], 6.25, places=2)
        # Drain the queued cancel command.
        p = self.poll("ps4-test-0001", status="idle")
        for cmd in p["commands"]:
            self.poll(
                "ps4-test-0001", status="idle",
                acks=[cmd["id"]], results=[{"id": cmd["id"], "ok": True}],
            )
        self.call("POST", "/api/admin/logout", token=self.token)
        self.token = None

    def test_zz_bad_inputs(self):
        # Runs last; logs in with the PIN set by test_full_flow.
        st, r = self.call("POST", "/api/admin/login", {"pin": "5678"})
        self.assertEqual(st, 200, r)
        tok = r["token"]
        st, _ = self.call("GET", "/api/admin/overview")
        self.assertEqual(st, 401)
        st, _ = self.call("POST", "/api/ps/poll", {"token": "nope"})
        self.assertEqual(st, 401)
        st, _ = self.call("POST", "/api/admin/sessions/start", {"device_id": 999, "duration_min": 30}, token=tok)
        self.assertEqual(st, 404)
        st, _ = self.call("POST", "/api/ps/register", {"device_key": "short"})
        self.assertEqual(st, 400)
        self.call("POST", "/api/admin/logout", token=tok)


if __name__ == "__main__":
    unittest.main(verbosity=2)
