"""
Playtime Guard - Server
=======================
سيرفر خفيف (Flask + SQLite) بيربط تطبيق الموبايل بأجهزة البلايستيشن 4
(عن طريق بيلود Playtime Guard Remote اللي شغال على أجهزة GoldHEN).

التشغيل:
    pip install -r requirements.txt
    python app.py

متغيرات اختيارية:
    PORT=8080            منفذ التشغيل
    DB_PATH=...          مسار قاعدة البيانات
    ADMIN_PIN=1234       الرقم السري الافتراضي أول مرة فقط
"""
import csv
import hashlib
import io
import json
import os
import secrets
import sqlite3
import threading
import time
from datetime import datetime, timedelta
from functools import wraps
from zoneinfo import ZoneInfo

from flask import Flask, Response, g, jsonify, request

# ----------------------------------------------------------------------------
# الإعدادات
# ----------------------------------------------------------------------------
BASE_DIR = os.path.dirname(os.path.abspath(__file__))
DB_PATH = os.environ.get(
    "DB_PATH", os.path.join(BASE_DIR, "data", "playtime_guard.db")
)
DEFAULT_PIN = os.environ.get("ADMIN_PIN", "1234")
OFFLINE_AFTER = float(os.environ.get("PS_OFFLINE_SECONDS", "15"))
# مهلة بعد انتهاء الوقت نستنى فيها البلايستيشن يبلغ إنه خلص، وبعدها نقفل الجلسة تلقائيًا
FIXED_GRACE = float(os.environ.get("FIXED_GRACE_SECONDS", "12"))
POLL_INTERVAL = 3
# الأوامر اللي البلايستيشن ما استلمهاش خلال المدة دي بتعتبر منتهية (مثلًا الجهاز كان فصل)
COMMAND_TTL = float(os.environ.get("COMMAND_TTL_SECONDS", "30"))
TOKEN_TTL_DAYS = 30
TZ = ZoneInfo("Africa/Cairo")

VALID_POWER_ACTIONS = ("turn_off", "rest_mode", "none")

app = Flask(__name__)
app.config["JSON_AS_ASCII"] = False

DB_LOCK = threading.RLock()


# ----------------------------------------------------------------------------
# قاعدة البيانات
# ----------------------------------------------------------------------------
def connect_db():
    os.makedirs(os.path.dirname(DB_PATH), exist_ok=True)
    conn = sqlite3.connect(DB_PATH, timeout=20)
    conn.row_factory = sqlite3.Row
    conn.execute("PRAGMA foreign_keys = ON")
    conn.execute("PRAGMA busy_timeout = 20000")
    return conn


def hash_pin(pin: str) -> str:
    return hashlib.sha256(("playtime-guard:" + str(pin)).encode("utf-8")).hexdigest()


def hash_token(token: str) -> str:
    return hashlib.sha256(("pg-token:" + str(token)).encode("utf-8")).hexdigest()


def init_db():
    os.makedirs(os.path.dirname(DB_PATH), exist_ok=True)
    conn = connect_db()
    try:
        conn.execute("PRAGMA journal_mode = WAL")
        conn.executescript(
            """
            CREATE TABLE IF NOT EXISTS settings (
                key   TEXT PRIMARY KEY,
                value TEXT NOT NULL
            );

            CREATE TABLE IF NOT EXISTS devices (
                id           INTEGER PRIMARY KEY AUTOINCREMENT,
                device_key   TEXT UNIQUE NOT NULL,
                agent_token  TEXT UNIQUE NOT NULL,
                name         TEXT NOT NULL,
                kind         TEXT NOT NULL DEFAULT 'ps4',
                created_at   REAL NOT NULL,
                last_seen    REAL NOT NULL DEFAULT 0,
                ps_status    TEXT NOT NULL DEFAULT '{}'
            );

            CREATE TABLE IF NOT EXISTS sessions (
                id                INTEGER PRIMARY KEY AUTOINCREMENT,
                device_id         INTEGER NOT NULL REFERENCES devices(id),
                customer_name     TEXT NOT NULL DEFAULT '',
                customer_phone    TEXT NOT NULL DEFAULT '',
                kind              TEXT NOT NULL DEFAULT 'fixed',
                duration_min      INTEGER NOT NULL,
                start_at          REAL NOT NULL,
                end_at            REAL NOT NULL,
                stopped_at        REAL,
                rate              REAL NOT NULL,
                amount            REAL NOT NULL DEFAULT 0,
                status            TEXT NOT NULL DEFAULT 'active'
                                  CHECK(status IN ('active','finished','cancelled')),
                minutes_used      REAL,
                start_command_id  INTEGER
            );

            CREATE INDEX IF NOT EXISTS idx_sessions_device_status
                ON sessions(device_id, status);
            CREATE INDEX IF NOT EXISTS idx_sessions_stopped
                ON sessions(stopped_at);

            CREATE TABLE IF NOT EXISTS commands (
                id         INTEGER PRIMARY KEY AUTOINCREMENT,
                device_id  INTEGER NOT NULL REFERENCES devices(id),
                type       TEXT NOT NULL,
                payload    TEXT NOT NULL DEFAULT '{}',
                created_at REAL NOT NULL,
                ack_at     REAL,
                result     TEXT
            );

            CREATE INDEX IF NOT EXISTS idx_commands_device
                ON commands(device_id, ack_at);

            CREATE TABLE IF NOT EXISTS tokens (
                token_hash TEXT PRIMARY KEY,
                created_at REAL NOT NULL,
                expires_at REAL NOT NULL
            );
            """
        )
        # Migration for databases created before customer phones were stored.
        session_cols = {
            r["name"] for r in conn.execute("PRAGMA table_info(sessions)").fetchall()
        }
        if "customer_phone" not in session_cols:
            conn.execute(
                "ALTER TABLE sessions ADD COLUMN customer_phone TEXT NOT NULL DEFAULT ''"
            )
        defaults = {
            "hourly_rate": "10",
            "currency": "ج.م",
            "shop_name": "Playtime Guard",
            "power_action": "rest_mode",
            "close_game": "1",
            "start_with_system": "1",
            "cafe_lock": "1",
        }
        for k, v in defaults.items():
            conn.execute(
                "INSERT OR IGNORE INTO settings(key, value) VALUES(?, ?)", (k, v)
            )
        row = conn.execute(
            "SELECT value FROM settings WHERE key='pin_hash'"
        ).fetchone()
        if row is None:
            conn.execute(
                "INSERT INTO settings(key, value) VALUES('pin_hash', ?)",
                (hash_pin(DEFAULT_PIN),),
            )
        if get_setting(conn, "cmd_epoch") is None:
            set_setting(conn, "cmd_epoch", secrets.token_hex(8))
        conn.commit()
    finally:
        conn.close()


def get_setting(conn, key, default=None):
    row = conn.execute("SELECT value FROM settings WHERE key=?", (key,)).fetchone()
    return row["value"] if row else default


def set_setting(conn, key, value):
    conn.execute(
        "INSERT INTO settings(key, value) VALUES(?, ?) "
        "ON CONFLICT(key) DO UPDATE SET value=excluded.value",
        (key, str(value)),
    )


def get_bool_setting(conn, key, default=True):
    raw = get_setting(conn, key, None)
    if raw is None:
        return default
    return str(raw).strip().lower() in ("1", "true", "yes", "on")


# ----------------------------------------------------------------------------
# أدوات مساعدة
# ----------------------------------------------------------------------------
def cairo_day_start(ts=None) -> float:
    dt = datetime.fromtimestamp(ts if ts is not None else time.time(), TZ)
    start = dt.replace(hour=0, minute=0, second=0, microsecond=0)
    return start.timestamp()


def cairo_month_start(ts=None) -> float:
    dt = datetime.fromtimestamp(ts if ts is not None else time.time(), TZ)
    start = dt.replace(day=1, hour=0, minute=0, second=0, microsecond=0)
    return start.timestamp()


def cairo_date_str(ts: float) -> str:
    return datetime.fromtimestamp(ts, TZ).strftime("%Y-%m-%d")


def cairo_datetime_str(ts: float) -> str:
    return datetime.fromtimestamp(ts, TZ).strftime("%Y-%m-%d %H:%M")


def settings_dict(conn):
    try:
        rate = float(get_setting(conn, "hourly_rate", "10"))
    except (TypeError, ValueError):
        rate = 10.0
    power = get_setting(conn, "power_action", "rest_mode")
    if power not in VALID_POWER_ACTIONS:
        power = "rest_mode"
    return {
        "hourly_rate": rate,
        "currency": get_setting(conn, "currency", "ج.م"),
        "shop_name": get_setting(conn, "shop_name", "Playtime Guard"),
        "power_action": power,
        "close_game": get_bool_setting(conn, "close_game", True),
        "start_with_system": get_bool_setting(conn, "start_with_system", True),
        "cafe_lock": get_bool_setting(conn, "cafe_lock", True),
    }


def error(msg, status=400):
    return jsonify({"error": msg}), status


def device_online(row, now=None) -> bool:
    if now is None:
        now = time.time()
    return (now - float(row["last_seen"] or 0)) <= OFFLINE_AFTER


def device_is_online(conn, device_id):
    row = conn.execute("SELECT * FROM devices WHERE id=?", (device_id,)).fetchone()
    return row is not None and device_online(row)


def queue_command(conn, device_id, ctype, payload=None):
    cur = conn.execute(
        "INSERT INTO commands(device_id, type, payload, created_at) VALUES(?,?,?,?)",
        (device_id, ctype, json.dumps(payload or {}, ensure_ascii=False), time.time()),
    )
    return cur.lastrowid


def get_active_session(conn, device_id):
    return conn.execute(
        "SELECT * FROM sessions WHERE device_id=? AND status='active' "
        "ORDER BY id DESC LIMIT 1",
        (device_id,),
    ).fetchone()


def finalize_session(conn, sess, stopped_at, amount, minutes_used, status="finished"):
    conn.execute(
        "UPDATE sessions SET status=?, stopped_at=?, amount=?, minutes_used=? "
        "WHERE id=?",
        (status, stopped_at, round(float(amount), 2), round(float(minutes_used), 2), sess["id"]),
    )


def _start_command_confirmed(conn, sess):
    """أمر البدء اتأكد إنه اتنفذ على البلايستيشن فعلاً؟"""
    if sess["start_command_id"] is None:
        return True
    cmd = conn.execute(
        "SELECT ack_at, result FROM commands WHERE id=?",
        (sess["start_command_id"],),
    ).fetchone()
    return cmd is not None and cmd["ack_at"] is not None and cmd["result"] == "ok"


def auto_finish_expired(conn):
    """احتياطي: لو البلايستيشن مقفلش الجلسة بنفسه (مثلًا دخل Rest Mode أو النت فصل)،
    نقفل الجلسة بعد مهلة صغيرة من وقت الانتهاء."""
    now = time.time()
    rows = conn.execute(
        "SELECT * FROM sessions WHERE status='active' AND end_at <= ?",
        (now - FIXED_GRACE,),
    ).fetchall()
    if not rows:
        return
    for s in rows:
        # ما نقفلش جلسة لسه أمر البدء بتاعها ما اتأكدش من البلايستيشن؛
        # الأوامر غير المؤكدة ليها انتهاء صلاحية (COMMAND_TTL) وبتتلغي لوحدها.
        if not _start_command_confirmed(conn, s):
            continue
        used_min = max(0.0, (float(s["end_at"]) - float(s["start_at"])) / 60.0)
        finalize_session(
            conn,
            s,
            stopped_at=s["end_at"],
            amount=s["amount"],
            minutes_used=round(used_min, 2),
            status="finished",
        )
    conn.commit()


def session_dict(row, now=None):
    if row is None:
        return None
    if now is None:
        now = time.time()
    d = {
        "id": row["id"],
        "device_id": row["device_id"],
        "customer_name": row["customer_name"],
        "customer_phone": row["customer_phone"] if "customer_phone" in row.keys() else "",
        "kind": row["kind"],
        "duration_min": row["duration_min"],
        "start_at": row["start_at"],
        "end_at": row["end_at"],
        "stopped_at": row["stopped_at"],
        "rate": row["rate"],
        "amount": row["amount"],
        "status": row["status"],
        "minutes_used": row["minutes_used"],
    }
    if row["status"] == "active":
        elapsed = max(0.0, now - row["start_at"])
        remaining = max(0.0, row["end_at"] - now)
        d["elapsed_seconds"] = int(elapsed)
        d["remaining_seconds"] = int(remaining)
        d["current_amount"] = row["amount"]
        d["minutes_used"] = round(elapsed / 60.0, 2)
    else:
        d["elapsed_seconds"] = int(
            max(0.0, (row["stopped_at"] or now) - row["start_at"])
        )
        d["remaining_seconds"] = 0
        d["current_amount"] = row["amount"]
    return d


def device_dict(conn, row, now):
    sess = get_active_session(conn, row["id"])
    online = device_online(row, now)
    try:
        st = json.loads(row["ps_status"] or "{}")
        if not isinstance(st, dict):
            st = {}
    except Exception:
        st = {}
    last = conn.execute(
        "SELECT duration_min, start_at, end_at, customer_name, customer_phone "
        "FROM sessions WHERE device_id=? AND status='finished' "
        "ORDER BY stopped_at DESC, id DESC LIMIT 1",
        (row["id"],),
    ).fetchone()
    last_session = None
    if last is not None:
        minutes = last["duration_min"]
        if last["end_at"] and last["start_at"]:
            minutes = max(1, int(round((float(last["end_at"]) - float(last["start_at"])) / 60.0)))
        last_session = {
            "duration_min": minutes,
            "customer_name": last["customer_name"] or "",
            "customer_phone": last["customer_phone"] or "",
        }
    return {
        "id": row["id"],
        "name": row["name"],
        "kind": row["kind"],
        "online": online,
        "last_seen": row["last_seen"],
        "last_seen_ago": int(max(0.0, now - float(row["last_seen"] or 0))),
        "ps_state": st.get("state", "idle"),
        "game_running": bool(st.get("gameRunning", False)),
        "game_active": bool(st.get("gameActive", False)),
        "game_title": st.get("gameTitleId", "") or "",
        "remaining_seconds": int(st.get("remainingSeconds", 0) or 0),
        "limit_seconds": int(st.get("limitSeconds", 0) or 0),
        "last_error": st.get("lastError", "") or "",
        "autorun_enabled": bool(st.get("autorunEnabled", False)),
        "session": session_dict(sess, now),
        "last_session": last_session,
    }


# ----------------------------------------------------------------------------
# دورة حياة الطلب + القفل
# ----------------------------------------------------------------------------
@app.before_request
def _before_request():
    if request.method == "OPTIONS":
        return None
    DB_LOCK.acquire()
    g._db_locked = True
    g.db = connect_db()
    return None


@app.teardown_request
def _teardown_request(exc):
    conn = getattr(g, "db", None)
    if conn is not None:
        try:
            conn.close()
        except Exception:
            pass
    if getattr(g, "_db_locked", False):
        g._db_locked = False
        DB_LOCK.release()


@app.after_request
def _after_request(resp):
    resp.headers["Access-Control-Allow-Origin"] = "*"
    resp.headers["Access-Control-Allow-Headers"] = "Content-Type, Authorization"
    resp.headers["Access-Control-Allow-Methods"] = "GET, POST, PUT, DELETE, OPTIONS"
    return resp


def admin_required(fn):
    @wraps(fn)
    def wrapper(*args, **kwargs):
        auth = request.headers.get("Authorization", "")
        token = auth[7:].strip() if auth.lower().startswith("bearer ") else ""
        if not token:
            return error("مطلوب تسجيل الدخول", 401)
        th = hash_token(token)
        row = g.db.execute(
            "SELECT * FROM tokens WHERE token_hash=?", (th,)
        ).fetchone()
        if row is None or row["expires_at"] < time.time():
            return error("انتهت صلاحية الجلسة — سجل الدخول تاني", 401)
        g.token_hash = th
        return fn(*args, **kwargs)

    return wrapper


# ----------------------------------------------------------------------------
# الصحة
# ----------------------------------------------------------------------------
@app.get("/")
def index():
    return jsonify(
        {
            "name": "Playtime Guard Server (PS4)",
            "status": "ok",
            "server_time": time.time(),
        }
    )


@app.get("/api/health")
def health():
    return jsonify(
        {
            "ok": True,
            "name": "Playtime Guard Server (PS4)",
            "version": "2.0.0",
            "server_time": time.time(),
        }
    )


# ----------------------------------------------------------------------------
# دخول الأدمن
# ----------------------------------------------------------------------------
@app.post("/api/admin/login")
def admin_login():
    data = request.get_json(silent=True) or {}
    pin = str(data.get("pin", "")).strip()
    if not pin:
        return error("اكتب الرقم السري")
    stored = get_setting(g.db, "pin_hash", "")
    if hash_pin(pin) != stored:
        time.sleep(0.4)
        return error("الرقم السري غير صحيح", 401)
    now = time.time()
    token = secrets.token_urlsafe(32)
    expires = now + TOKEN_TTL_DAYS * 86400
    g.db.execute("DELETE FROM tokens WHERE expires_at < ?", (now,))
    g.db.execute(
        "INSERT INTO tokens(token_hash, created_at, expires_at) VALUES(?,?,?)",
        (hash_token(token), now, expires),
    )
    g.db.commit()
    return jsonify(
        {
            "token": token,
            "expires_at": expires,
            "server_time": now,
            "shop_name": get_setting(g.db, "shop_name", "Playtime Guard"),
        }
    )


@app.post("/api/admin/logout")
@admin_required
def admin_logout():
    g.db.execute("DELETE FROM tokens WHERE token_hash=?", (g.token_hash,))
    g.db.commit()
    return jsonify({"ok": True})


@app.post("/api/admin/change-pin")
@admin_required
def change_pin():
    data = request.get_json(silent=True) or {}
    current_pin = str(data.get("current_pin", "")).strip()
    new_pin = str(data.get("new_pin", "")).strip()
    if hash_pin(current_pin) != get_setting(g.db, "pin_hash", ""):
        return error("الرقم السري الحالي غير صحيح", 400)
    if len(new_pin) < 4 or len(new_pin) > 20:
        return error("الرقم السري الجديد لازم يكون من 4 لـ 20 رقم/حرف")
    set_setting(g.db, "pin_hash", hash_pin(new_pin))
    g.db.execute("DELETE FROM tokens WHERE token_hash != ?", (g.token_hash,))
    g.db.commit()
    return jsonify({"ok": True})


# ----------------------------------------------------------------------------
# نظرة عامة
# ----------------------------------------------------------------------------
@app.get("/api/admin/overview")
@admin_required
def admin_overview():
    now = time.time()
    auto_finish_expired(g.db)
    rows = g.db.execute("SELECT * FROM devices ORDER BY id ASC").fetchall()
    devices = [device_dict(g.db, r, now) for r in rows]

    today_start = cairo_day_start(now)
    tomorrow = today_start + 86400
    week_start = today_start - 6 * 86400
    month_start = cairo_month_start(now)

    def sum_revenue(since):
        r = g.db.execute(
            "SELECT COALESCE(SUM(amount),0) AS total, COUNT(*) AS cnt, "
            "COALESCE(SUM(COALESCE(minutes_used, 0)),0) AS mins "
            "FROM sessions WHERE status='finished' AND stopped_at >= ? "
            "AND stopped_at < ?",
            (since, tomorrow),
        ).fetchone()
        return (
            round(float(r["total"] or 0), 2),
            int(r["cnt"] or 0),
            round(float(r["mins"] or 0), 1),
        )

    today_total, today_count, today_minutes = sum_revenue(today_start)
    week_total, week_count, week_minutes = sum_revenue(week_start)
    month_total, month_count, month_minutes = sum_revenue(month_start)

    recent_rows = g.db.execute(
        "SELECT customer_name, customer_phone FROM sessions "
        "WHERE customer_name != '' ORDER BY id DESC LIMIT 60"
    ).fetchall()
    recent_customers = []
    seen_customers = set()
    for r in recent_rows:
        cname = (r["customer_name"] or "").strip()
        if not cname or cname in seen_customers:
            continue
        seen_customers.add(cname)
        recent_customers.append(
            {"name": cname, "phone": (r["customer_phone"] or "").strip()}
        )
        if len(recent_customers) >= 10:
            break

    active_amount = 0.0
    active_count = 0
    for d in devices:
        s = d["session"]
        if s:
            active_count += 1
            active_amount += float(s.get("current_amount") or 0)

    return jsonify(
        {
            "server_time": now,
            "settings": settings_dict(g.db),
            "devices": devices,
            "recent_customers": recent_customers,
            "totals": {
                "today": today_total,
                "today_sessions": today_count,
                "today_minutes": today_minutes,
                "week": week_total,
                "week_sessions": week_count,
                "week_minutes": week_minutes,
                "month": month_total,
                "month_sessions": month_count,
                "month_minutes": month_minutes,
                "active_amount": round(active_amount, 2),
                "active_count": active_count,
                "online_devices": sum(1 for d in devices if d["online"]),
                "total_devices": len(devices),
            },
        }
    )


# ----------------------------------------------------------------------------
# الجلسات
# ----------------------------------------------------------------------------
@app.post("/api/admin/sessions/start")
@admin_required
def start_session():
    data = request.get_json(silent=True) or {}
    try:
        device_id = int(data.get("device_id"))
    except (TypeError, ValueError):
        return error("جهاز غير معروف")
    customer_name = str(data.get("customer_name", "") or "").strip()[:60]
    customer_phone = str(data.get("customer_phone", "") or "").strip()[:30]
    try:
        duration_min = int(data.get("duration_min"))
    except (TypeError, ValueError):
        return error("حدد مدة الجلسة بالدقايق")
    if duration_min < 1 or duration_min > 720:
        return error("المدة لازم تكون بين دقيقة و 720 دقيقة (12 ساعة)")

    auto_finish_expired(g.db)
    device = g.db.execute(
        "SELECT * FROM devices WHERE id=?", (device_id,)
    ).fetchone()
    if device is None:
        return error("الجهاز غير موجود", 404)
    now = time.time()
    if not device_online(device, now):
        return error("البلايستيشن مش متصل بالسيرفر دلوقتي — اتأكد إنه شغال والبرنامج شغال", 409)
    if get_active_session(g.db, device_id) is not None:
        return error("في جلسة شغالة بالفعل على الجهاز ده", 409)

    rate = float(get_setting(g.db, "hourly_rate", "10"))
    end_at = now + duration_min * 60
    amount = round(duration_min / 60.0 * rate, 2)

    cur = g.db.execute(
        "INSERT INTO sessions(device_id, customer_name, customer_phone, kind, duration_min, "
        "start_at, end_at, rate, amount, status) VALUES(?,?,?,'fixed',?,?,?,?,?, 'active')",
        (device_id, customer_name, customer_phone, duration_min, now, end_at, rate, amount),
    )
    sid = cur.lastrowid
    cmd_id = queue_command(g.db, device_id, "start", {"minutes": duration_min})
    g.db.execute("UPDATE sessions SET start_command_id=? WHERE id=?", (cmd_id, sid))
    g.db.commit()
    row = g.db.execute("SELECT * FROM sessions WHERE id=?", (sid,)).fetchone()
    device = g.db.execute("SELECT * FROM devices WHERE id=?", (device_id,)).fetchone()
    return jsonify(
        {
            "ok": True,
            "session": session_dict(row, now),
            "device": device_dict(g.db, device, now),
            "server_time": now,
        }
    )


@app.post("/api/admin/sessions/<int:sid>/extend")
@admin_required
def extend_session(sid):
    data = request.get_json(silent=True) or {}
    try:
        minutes = int(data.get("minutes"))
    except (TypeError, ValueError):
        return error("حدد عدد الدقايق")
    if minutes < 1 or minutes > 240:
        return error("عدد الدقايق لازم يكون بين 1 و 240")
    auto_finish_expired(g.db)
    row = g.db.execute("SELECT * FROM sessions WHERE id=?", (sid,)).fetchone()
    if row is None:
        return error("الجلسة غير موجودة", 404)
    if row["status"] != "active":
        return error("الجلسة دي خلقت/خلصت بالفعل — ابدأ جلسة جديدة", 409)
    device = g.db.execute(
        "SELECT * FROM devices WHERE id=?", (row["device_id"],)
    ).fetchone()
    now = time.time()
    if not device_online(device, now):
        return error("البلايستيشن مش متصل بالسيرفر دلوقتي — مش هينفع تمديد الوقت", 409)
    new_end = row["end_at"] + minutes * 60
    if new_end - now > 720 * 60:
        return error("الوقت المتبقي مش ممكن يزيد عن 12 ساعة", 400)
    added = round(minutes / 60.0 * float(row["rate"]), 2)
    new_amount = round(float(row["amount"]) + added, 2)
    g.db.execute(
        "UPDATE sessions SET end_at=?, amount=? WHERE id=?",
        (new_end, new_amount, sid),
    )
    queue_command(g.db, row["device_id"], "extend", {"minutes": minutes, "session_id": sid})
    g.db.commit()
    row = g.db.execute("SELECT * FROM sessions WHERE id=?", (sid,)).fetchone()
    return jsonify(
        {
            "ok": True,
            "session": session_dict(row, now),
            "added_amount": added,
            "server_time": now,
        }
    )


@app.post("/api/admin/sessions/<int:sid>/stop")
@admin_required
def stop_session(sid):
    data = request.get_json(silent=True) or {}
    action = str(data.get("action", "none") or "none").strip()
    auto_finish_expired(g.db)
    row = g.db.execute("SELECT * FROM sessions WHERE id=?", (sid,)).fetchone()
    if row is None:
        return error("الجلسة غير موجودة", 404)
    if row["status"] != "active":
        return jsonify(
            {"ok": True, "session": session_dict(row), "server_time": time.time()}
        )
    now = time.time()
    if not _start_command_confirmed(g.db, row):
        # الجلسة خلصت قبل ما البلايستيشن يأكد استلام أمر البدء → تتلغى مجانًا
        # وأمر البدء اللي لسه ما اتسلمش يتشال عشان ما يبدأش مؤقت بعد كده.
        if row["start_command_id"] is not None:
            g.db.execute(
                "UPDATE commands SET ack_at=?, result='cancelled' "
                "WHERE id=? AND ack_at IS NULL",
                (now, row["start_command_id"]),
            )
        finalize_session(g.db, row, now, 0.0, 0.0, "cancelled")
    else:
        elapsed_min = max(0.0, (now - row["start_at"]) / 60.0)
        final_amount = float(row["amount"])  # الجلسة مدفوعة مقدمًا
        finalize_session(g.db, row, now, final_amount, round(elapsed_min, 2), "finished")
    queue_command(g.db, row["device_id"], "cancel", {})
    if action in ("turn_off", "rest_mode"):
        queue_command(g.db, row["device_id"], "action", {"action": action})
    g.db.commit()
    row = g.db.execute("SELECT * FROM sessions WHERE id=?", (sid,)).fetchone()
    return jsonify(
        {
            "ok": True,
            "session": session_dict(row, now),
            "server_time": now,
        }
    )


# ----------------------------------------------------------------------------
# التحكم في الأجهزة
# ----------------------------------------------------------------------------
def _get_device_or_none(device_id):
    return g.db.execute("SELECT * FROM devices WHERE id=?", (device_id,)).fetchone()


@app.post("/api/admin/devices/<int:did>/rename")
@admin_required
def rename_device(did):
    data = request.get_json(silent=True) or {}
    name = str(data.get("name", "") or "").strip()
    if not name:
        return error("اكتب اسم الجهاز")
    if len(name) > 40:
        return error("الاسم طويل أوي (أقصى 40 حرف)")
    device = _get_device_or_none(did)
    if device is None:
        return error("الجهاز مش موجود", 404)
    g.db.execute("UPDATE devices SET name=? WHERE id=?", (name, did))
    g.db.commit()
    return jsonify({"ok": True})


@app.post("/api/admin/devices/<int:did>/command")
@admin_required
def device_command(did):
    data = request.get_json(silent=True) or {}
    ctype = str(data.get("type", "")).strip()
    device = _get_device_or_none(did)
    if device is None:
        return error("الجهاز مش موجود", 404)
    if not device_online(device):
        return error("البلايستيشن مش متصل بالسيرفر دلوقتي", 409)

    if ctype == "message":
        text = str(data.get("text", "") or "").strip()[:200]
        if not text:
            return error("اكتب نص الرسالة")
        queue_command(g.db, did, "message", {"text": text})
    elif ctype == "close_game":
        queue_command(g.db, did, "close_game", {})
    elif ctype == "action":
        action = str(data.get("action", "") or "").strip()
        if action not in VALID_POWER_ACTIONS:
            return error("أمر غير معروف")
        queue_command(g.db, did, "action", {"action": action})
    else:
        return error("أمر غير معروف")
    g.db.commit()
    return jsonify({"ok": True})


# ----------------------------------------------------------------------------
# الإحصائيات والسجل
# ----------------------------------------------------------------------------
def _session_filter_clause(args):
    """Shared WHERE builder for the history list and the CSV export."""
    where = ["s.status='finished'"]
    params = []
    date_str = args.get("date")
    if date_str:
        try:
            dt = datetime.strptime(date_str, "%Y-%m-%d").replace(tzinfo=TZ)
        except (TypeError, ValueError):
            return None, None, "صيغة التاريخ لازم تكون YYYY-MM-DD"
        start = dt.timestamp()
        where.append("s.stopped_at >= ? AND s.stopped_at < ?")
        params.extend([start, start + 86400])
    from_str = args.get("from")
    if from_str:
        try:
            dt = datetime.strptime(from_str, "%Y-%m-%d").replace(tzinfo=TZ)
        except (TypeError, ValueError):
            return None, None, "صيغة تاريخ البداية لازم تكون YYYY-MM-DD"
        where.append("s.stopped_at >= ?")
        params.append(dt.timestamp())
    to_str = args.get("to")
    if to_str:
        try:
            dt = datetime.strptime(to_str, "%Y-%m-%d").replace(tzinfo=TZ)
        except (TypeError, ValueError):
            return None, None, "صيغة تاريخ النهاية لازم تكون YYYY-MM-DD"
        where.append("s.stopped_at < ?")
        params.append(dt.timestamp() + 86400)
    q = str(args.get("q", "") or "").strip()[:60]
    if q:
        like = "%" + q + "%"
        where.append("(s.customer_name LIKE ? OR s.customer_phone LIKE ? OR d.name LIKE ?)")
        params.extend([like, like, like])
    device_id = args.get("device_id")
    if device_id:
        try:
            did = int(device_id)
        except (TypeError, ValueError):
            return None, None, "رقم الجهاز غير صحيح"
        where.append("s.device_id = ?")
        params.append(did)
    return " AND ".join(where), params, None


def _query_sessions(conn, args, limit):
    clause, params, err = _session_filter_clause(args)
    if err:
        return None, err
    rows = conn.execute(
        "SELECT s.*, d.name AS device_name FROM sessions s "
        "JOIN devices d ON d.id = s.device_id WHERE "
        + clause
        + " ORDER BY s.stopped_at DESC, s.id DESC LIMIT ?",
        tuple(params) + (limit,),
    ).fetchall()
    return rows, None


@app.get("/api/admin/stats")
@admin_required
def admin_stats():
    try:
        days = int(request.args.get("days", "7"))
    except ValueError:
        days = 7
    days = max(1, min(days, 90))
    now = time.time()
    auto_finish_expired(g.db)
    today_start = cairo_day_start(now)
    first_day = today_start - (days - 1) * 86400
    end_ts = today_start + 86400

    keys = [cairo_date_str(first_day + i * 86400) for i in range(days)]
    buckets = {
        k: {"date": k, "revenue": 0.0, "sessions": 0, "minutes": 0.0}
        for k in keys
    }
    peak_hours = [0] * 24

    rows = g.db.execute(
        "SELECT customer_name, amount, start_at, stopped_at, minutes_used, duration_min "
        "FROM sessions WHERE status='finished' AND stopped_at >= ? AND stopped_at < ?",
        (first_day, end_ts),
    ).fetchall()
    total_rev = 0.0
    total_sessions = 0
    total_minutes = 0.0
    customers_map = {}
    for r in rows:
        amount = float(r["amount"] or 0)
        minutes = float(
            r["minutes_used"] if r["minutes_used"] is not None else (r["duration_min"] or 0)
        )
        key = cairo_date_str(r["stopped_at"])
        if key in buckets:
            buckets[key]["revenue"] += amount
            buckets[key]["sessions"] += 1
            buckets[key]["minutes"] += minutes
        total_rev += amount
        total_sessions += 1
        total_minutes += minutes
        hour = datetime.fromtimestamp(float(r["start_at"]), TZ).hour
        if 0 <= hour < 24:
            peak_hours[hour] += 1
        cname = (r["customer_name"] or "").strip()
        if cname:
            c = customers_map.setdefault(
                cname, {"name": cname, "sessions": 0, "revenue": 0.0, "minutes": 0.0}
            )
            c["sessions"] += 1
            c["revenue"] += amount
            c["minutes"] += minutes

    daily = [
        {
            "date": k,
            "revenue": round(buckets[k]["revenue"], 2),
            "sessions": buckets[k]["sessions"],
            "minutes": round(buckets[k]["minutes"], 1),
        }
        for k in keys
    ]

    by_customer = [
        {
            "name": c["name"],
            "sessions": c["sessions"],
            "revenue": round(c["revenue"], 2),
            "minutes": round(c["minutes"], 1),
        }
        for c in sorted(
            customers_map.values(), key=lambda x: (-x["revenue"], -x["sessions"])
        )[:8]
    ]

    by_dev = g.db.execute(
        "SELECT d.id AS device_id, d.name AS device_name, "
        "COALESCE(SUM(s.amount),0) AS revenue, COUNT(s.id) AS sessions "
        "FROM sessions s JOIN devices d ON d.id = s.device_id "
        "WHERE s.status='finished' AND s.stopped_at >= ? AND s.stopped_at < ? "
        "GROUP BY d.id ORDER BY revenue DESC",
        (first_day, end_ts),
    ).fetchall()
    by_device = [
        {
            "device_id": r["device_id"],
            "device_name": r["device_name"],
            "revenue": round(float(r["revenue"] or 0), 2),
            "sessions": int(r["sessions"] or 0),
        }
        for r in by_dev
    ]

    return jsonify(
        {
            "server_time": now,
            "days": days,
            "daily": daily,
            "by_device": by_device,
            "by_customer": by_customer,
            "peak_hours": peak_hours,
            "totals": {
                "revenue": round(total_rev, 2),
                "sessions": total_sessions,
                "minutes": round(total_minutes, 1),
            },
        }
    )


@app.get("/api/admin/sessions")
@admin_required
def admin_sessions():
    try:
        limit = int(request.args.get("limit", "60"))
    except ValueError:
        limit = 60
    limit = max(1, min(limit, 300))
    auto_finish_expired(g.db)
    now = time.time()
    rows, err = _query_sessions(g.db, request.args, limit)
    if err:
        return error(err)
    out = []
    for r in rows:
        item = session_dict(r, now)
        item["device_name"] = r["device_name"]
        out.append(item)
    return jsonify({"server_time": now, "sessions": out})


@app.get("/api/admin/sessions.csv")
@admin_required
def admin_sessions_csv():
    auto_finish_expired(g.db)
    rows, err = _query_sessions(g.db, request.args, 5000)
    if err:
        return error(err)
    currency = get_setting(g.db, "currency", "ج.م")
    out = io.StringIO()
    out.write("\ufeff")  # BOM so Excel opens the Arabic text correctly
    writer = csv.writer(out)
    writer.writerow(
        [
            "رقم الجلسة",
            "التاريخ",
            "الجهاز",
            "العميل",
            "رقم الهاتف",
            "المدة الأصلية (دقيقة)",
            "الوقت المستخدم (دقيقة)",
            "سعر الساعة",
            "المبلغ",
            "العملة",
            "الحالة",
        ]
    )
    for r in rows:
        writer.writerow(
            [
                r["id"],
                cairo_datetime_str(r["stopped_at"]),
                r["device_name"],
                r["customer_name"],
                r["customer_phone"] or "",
                r["duration_min"],
                round(float(r["minutes_used"] or 0), 2),
                r["rate"],
                round(float(r["amount"] or 0), 2),
                currency,
                "منتهية" if r["status"] == "finished" else r["status"],
            ]
        )
    stamp = datetime.now(TZ).strftime("%Y%m%d-%H%M")
    return Response(
        out.getvalue(),
        content_type="text/csv; charset=utf-8",
        headers={
            "Content-Disposition": "attachment; filename=playtime-sessions-%s.csv" % stamp
        },
    )


@app.get("/api/admin/customers")
@admin_required
def admin_customers():
    auto_finish_expired(g.db)
    now = time.time()
    q = str(request.args.get("q", "") or "").strip().lower()
    rows = g.db.execute(
        "SELECT s.customer_name, s.customer_phone, s.amount, s.status, s.start_at, "
        "s.minutes_used, s.duration_min, s.device_id, d.name AS device_name "
        "FROM sessions s JOIN devices d ON d.id = s.device_id "
        "WHERE s.customer_name != '' ORDER BY s.start_at DESC, s.id DESC"
    ).fetchall()
    customers = {}
    for r in rows:
        name = (r["customer_name"] or "").strip()
        if not name:
            continue
        entry = customers.get(name)
        if entry is None:
            entry = {
                "name": name,
                "phone": "",
                "sessions": 0,
                "cancelled": 0,
                "total_spent": 0.0,
                "minutes": 0.0,
                "first_visit": r["start_at"],
                "last_visit": r["start_at"],
                "last_device": r["device_name"],
            }
            customers[name] = entry
        if not entry["phone"] and (r["customer_phone"] or "").strip():
            entry["phone"] = (r["customer_phone"] or "").strip()
        if r["start_at"] is not None:
            if entry["first_visit"] is None or r["start_at"] < entry["first_visit"]:
                entry["first_visit"] = r["start_at"]
            if entry["last_visit"] is None or r["start_at"] > entry["last_visit"]:
                entry["last_visit"] = r["start_at"]
        if r["status"] == "finished":
            entry["sessions"] += 1
            entry["total_spent"] += float(r["amount"] or 0)
            used = r["minutes_used"] if r["minutes_used"] is not None else r["duration_min"]
            entry["minutes"] += float(used or 0)
        else:
            entry["cancelled"] += 1

    out = []
    for entry in sorted(
        customers.values(), key=lambda x: x["last_visit"] or 0, reverse=True
    ):
        if q and q not in entry["name"].lower() and q not in entry["phone"].lower():
            continue
        out.append(
            {
                "name": entry["name"],
                "phone": entry["phone"],
                "sessions": entry["sessions"],
                "cancelled": entry["cancelled"],
                "total_spent": round(entry["total_spent"], 2),
                "minutes": round(entry["minutes"], 1),
                "first_visit": entry["first_visit"],
                "last_visit": entry["last_visit"],
                "last_device": entry["last_device"],
            }
        )
    return jsonify({"server_time": now, "customers": out, "count": len(out)})


@app.get("/api/admin/backup")
@admin_required
def admin_backup():
    auto_finish_expired(g.db)
    now = time.time()
    devices = g.db.execute(
        "SELECT id, device_key, name, kind, created_at, last_seen FROM devices ORDER BY id"
    ).fetchall()
    sessions = g.db.execute("SELECT * FROM sessions ORDER BY id").fetchall()

    def row_dict(row):
        return {k: row[k] for k in row.keys()}

    payload = {
        "app": "Playtime Guard",
        "format": 1,
        "exported_at": now,
        "exported_at_local": cairo_datetime_str(now),
        "settings": settings_dict(g.db),
        "devices": [row_dict(d) for d in devices],
        "sessions": [row_dict(s) for s in sessions],
    }
    stamp = datetime.now(TZ).strftime("%Y%m%d-%H%M%S")
    return Response(
        json.dumps(payload, ensure_ascii=False, indent=2),
        content_type="application/json; charset=utf-8",
        headers={
            "Content-Disposition": "attachment; filename=playtime-guard-backup-%s.json"
            % stamp
        },
    )


# ----------------------------------------------------------------------------
# الإعدادات
# ----------------------------------------------------------------------------
@app.get("/api/admin/settings")
@admin_required
def get_settings():
    return jsonify({"server_time": time.time(), "settings": settings_dict(g.db)})


@app.put("/api/admin/settings")
@admin_required
def update_settings():
    data = request.get_json(silent=True) or {}
    if "hourly_rate" in data:
        try:
            rate = float(data["hourly_rate"])
        except (TypeError, ValueError):
            return error("سعر الساعة لازم يكون رقم")
        if rate <= 0 or rate > 10000:
            return error("سعر الساعة لازم يكون أكبر من صفر ومعقول")
        set_setting(g.db, "hourly_rate", round(rate, 2))
    if "shop_name" in data:
        name = str(data["shop_name"] or "").strip()
        if not name or len(name) > 60:
            return error("اسم المحل لازم يكون من 1 لـ 60 حرف")
        set_setting(g.db, "shop_name", name)
    if "currency" in data:
        cur = str(data["currency"] or "").strip()
        if not cur or len(cur) > 10:
            return error("العملة غير صحيحة")
        set_setting(g.db, "currency", cur)
    if "power_action" in data:
        power = str(data["power_action"] or "").strip()
        if power not in VALID_POWER_ACTIONS:
            return error("إجراء انتهاء الوقت غير صحيح")
        set_setting(g.db, "power_action", power)
    for key in ("close_game", "start_with_system", "cafe_lock"):
        if key in data:
            set_setting(g.db, key, "1" if bool(data[key]) else "0")
    g.db.commit()
    return jsonify({"ok": True, "settings": settings_dict(g.db)})


# ----------------------------------------------------------------------------
# نقاط اتصال بيلود البلايستيشن
# ----------------------------------------------------------------------------
@app.post("/api/ps/register")
def ps_register():
    data = request.get_json(silent=True) or {}
    device_key = str(data.get("device_key", "")).strip()
    name = str(data.get("name", "") or "").strip()[:40] or "PS4"
    if len(device_key) < 8 or len(device_key) > 128:
        return error("device_key غير صحيح")
    now = time.time()
    row = g.db.execute(
        "SELECT * FROM devices WHERE device_key=?", (device_key,)
    ).fetchone()
    if row is None:
        token = secrets.token_urlsafe(32)
        cur = g.db.execute(
            "INSERT INTO devices(device_key, agent_token, name, kind, created_at, "
            "last_seen, ps_status) VALUES(?,?,?, 'ps4', ?, ?, '{}')",
            (device_key, token, name, now, now),
        )
        g.db.commit()
        device_id = cur.lastrowid
        final_name = name
    else:
        device_id = row["id"]
        token = row["agent_token"]
        final_name = row["name"]
        g.db.execute(
            "UPDATE devices SET last_seen=? WHERE id=?", (now, device_id)
        )
        g.db.commit()
    return jsonify(
        {
            "device_id": device_id,
            "token": token,
            "name": final_name,
            "server_time": now,
            "poll_interval": POLL_INTERVAL,
            "cmd_epoch": get_setting(g.db, "cmd_epoch", ""),
        }
    )


def _command_payload(cmd):
    try:
        payload = json.loads(cmd["payload"] or "{}")
        return payload if isinstance(payload, dict) else {}
    except Exception:
        return {}


def _cancel_session_for_start(conn, cmd, now):
    """أمر البدء فشل/انتهت صلاحيته قبل ما البلايستيشن ينفذه → إلغاء الجلسة."""
    sess = conn.execute(
        "SELECT * FROM sessions WHERE start_command_id=? AND status='active'",
        (cmd["id"],),
    ).fetchone()
    if sess is not None:
        finalize_session(conn, sess, now, 0.0, 0.0, "cancelled")


def _rollback_extension(conn, cmd, now):
    """أمر التمديد فشل/انتهت صلاحيته → نرجّع وقت وفلوس الجلسة زي ما كانوا."""
    payload = _command_payload(cmd)
    try:
        sid = int(payload.get("session_id"))
        minutes = int(payload.get("minutes"))
    except (TypeError, ValueError):
        return
    if minutes <= 0:
        return
    sess = conn.execute(
        "SELECT * FROM sessions WHERE id=? AND device_id=? AND status IN ('active','finished')",
        (sid, cmd["device_id"]),
    ).fetchone()
    if sess is None:
        return
    added = round(minutes / 60.0 * float(sess["rate"]), 2)
    new_end = float(sess["end_at"]) - minutes * 60
    new_amount = max(0.0, round(float(sess["amount"]) - added, 2))
    conn.execute(
        "UPDATE sessions SET end_at=?, amount=? WHERE id=?",
        (new_end, new_amount, sid),
    )


def _apply_command_acks(conn, device_id, data, now):
    """يعالج تأكيدات الأوامر اللي البلايستيشن نفذها ويرجّع أي أخطاء اتنفذت."""
    result_map = {}
    for r in data.get("results") or []:
        if not isinstance(r, dict):
            continue
        try:
            rid = int(r.get("id"))
        except (TypeError, ValueError):
            continue
        if r.get("ok"):
            result_map[rid] = "ok"
        else:
            err_text = str(r.get("error") or "failed")[:260]
            result_map[rid] = "error: " + err_text

    for raw_id in data.get("acks") or []:
        try:
            cid = int(raw_id)
        except (TypeError, ValueError):
            continue
        cmd = conn.execute(
            "SELECT * FROM commands WHERE id=? AND device_id=?", (cid, device_id)
        ).fetchone()
        if cmd is None or cmd["ack_at"] is not None:
            continue
        result = result_map.get(cid, "ok")
        conn.execute(
            "UPDATE commands SET ack_at=?, result=? WHERE id=?", (now, result, cid)
        )
        if result != "ok":
            if cmd["type"] == "start":
                _cancel_session_for_start(conn, cmd, now)
            elif cmd["type"] == "extend":
                _rollback_extension(conn, cmd, now)


def _expire_stale_commands(conn, device_id, now):
    """الأوامر القديمة اللي ما اتأكدتش خلال COMMAND_TTL ثانية تتلغى بدل ما تتنفذ متأخر."""
    stale = conn.execute(
        "SELECT * FROM commands WHERE device_id=? AND ack_at IS NULL AND created_at < ?",
        (device_id, now - COMMAND_TTL),
    ).fetchall()
    for cmd in stale:
        cur = conn.execute(
            "UPDATE commands SET ack_at=?, result='expired' WHERE id=? AND ack_at IS NULL",
            (now, cmd["id"]),
        )
        if cur.rowcount != 1:
            continue
        if cmd["type"] == "start":
            _cancel_session_for_start(conn, cmd, now)
        elif cmd["type"] == "extend":
            _rollback_extension(conn, cmd, now)


@app.post("/api/ps/poll")
def ps_poll():
    data = request.get_json(silent=True) or {}
    token = str(data.get("token", "")).strip()
    if not token:
        return error("مطلوب توكن", 401)
    device = g.db.execute(
        "SELECT * FROM devices WHERE agent_token=?", (token,)
    ).fetchone()
    if device is None:
        return error("توكن غير صحيح", 401)
    now = time.time()
    device_id = device["id"]

    status = data.get("status")
    if not isinstance(status, dict):
        status = {}
    _apply_command_acks(g.db, device_id, data, now)
    _expire_stale_commands(g.db, device_id, now)
    g.db.commit()
    auto_finish_expired(g.db)

    g.db.execute(
        "UPDATE devices SET last_seen=?, ps_status=? WHERE id=?",
        (now, json.dumps(status, ensure_ascii=False), device_id),
    )

    ps_state = str(status.get("state", "idle") or "idle")
    active = get_active_session(g.db, device_id)

    # 1) لو فيه جلسة شغالة على السيرفر والبلايستيشن رجع idle بعد ما استلم أمر البدء → الجلسة خلصت
    if active is not None and ps_state == "idle" and _start_command_confirmed(g.db, active):
        elapsed_min = max(0.0, (now - active["start_at"]) / 60.0)
        finalize_session(
            g.db, active, stopped_at=now, amount=active["amount"],
            minutes_used=round(elapsed_min, 2), status="finished",
        )
        active = None

    # 2) لو مفيش جلسة شغالة على السيرفر بس البلايستيشن لسه فيه مؤقت شغال → اطلب إلغاءه
    if active is None and ps_state in ("armed", "running", "paused"):
        pending_cancel = g.db.execute(
            "SELECT id FROM commands WHERE device_id=? AND type='cancel' AND ack_at IS NULL LIMIT 1",
            (device_id,),
        ).fetchone()
        if pending_cancel is None:
            queue_command(g.db, device_id, "cancel", {})

    # 3) تأكيدات قديمة خلصت؟ نحذف الأوامر المؤكدة الأقدم من 7 أيام (تنظيف)
    #    (بنعملها بندرة عشان تبقى خفيفة)
    if int(now) % 3600 < POLL_INTERVAL + 1:
        g.db.execute(
            "DELETE FROM commands WHERE ack_at IS NOT NULL AND ack_at < ?",
            (now - 7 * 86400,),
        )

    g.db.commit()

    # الأوامر اللي لسه متأكدتش
    cmd_rows = g.db.execute(
        "SELECT * FROM commands WHERE device_id=? AND ack_at IS NULL ORDER BY id ASC LIMIT 20",
        (device_id,),
    ).fetchall()
    commands = []
    for c in cmd_rows:
        payload = _command_payload(c)
        item = {"id": c["id"], "type": c["type"]}
        item.update(payload)
        commands.append(item)
        if c["type"] == "action":
            # أمر الإطفاء/الرست مود ممكن يقطع النت قبل ما البلايستيشن يرد بالتأكيد،
            # فبنعتبره اتبعت أول ما دخل في رد الـ poll عشان ما يتكررش بعد التشغيل.
            g.db.execute(
                "UPDATE commands SET ack_at=?, result='dispatched' WHERE id=? AND ack_at IS NULL",
                (now, c["id"]),
            )
    if any(c["type"] == "action" for c in cmd_rows):
        g.db.commit()

    st = settings_dict(g.db)
    device = g.db.execute("SELECT * FROM devices WHERE id=?", (device_id,)).fetchone()
    return jsonify(
        {
            "server_time": now,
            "device": {"id": device["id"], "name": device["name"]},
            "cmd_epoch": get_setting(g.db, "cmd_epoch", ""),
            "config": {
                "power_action": st["power_action"],
                "close_game": st["close_game"],
                "start_with_system": st["start_with_system"],
                "cafe_lock": st["cafe_lock"],
                "poll_interval": POLL_INTERVAL,
                "shop_name": st["shop_name"],
                "currency": st["currency"],
            },
            "commands": commands,
        }
    )


# ----------------------------------------------------------------------------
# مراقب الخلفية: يقفل الجلسات المنتهية حتى بدون أي طلبات
# ----------------------------------------------------------------------------
def _expire_all_stale_commands(conn, now):
    rows = conn.execute(
        "SELECT DISTINCT device_id FROM commands WHERE ack_at IS NULL AND created_at < ?",
        (now - COMMAND_TTL,),
    ).fetchall()
    for row in rows:
        _expire_stale_commands(conn, row["device_id"], now)
    if rows:
        conn.commit()


def _reaper_loop():
    while True:
        time.sleep(1.0)
        try:
            with DB_LOCK:
                conn = connect_db()
                try:
                    auto_finish_expired(conn)
                    _expire_all_stale_commands(conn, time.time())
                finally:
                    conn.close()
        except Exception as exc:  # pragma: no cover
            print("[reaper] error:", exc, flush=True)


init_db()
_reaper = threading.Thread(target=_reaper_loop, name="pg-reaper", daemon=True)
_reaper.start()


if __name__ == "__main__":
    port = int(os.environ.get("PORT", "8080"))
    print("Playtime Guard server (PS4) running on http://0.0.0.0:%d" % port, flush=True)
    print("Database:", DB_PATH, flush=True)
    app.run(host="0.0.0.0", port=port, threaded=True, debug=False)
