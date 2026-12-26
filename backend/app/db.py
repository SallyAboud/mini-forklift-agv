"""SQLite layer: schema, seed data, tiny query helper."""
import sqlite3, threading, time
from pathlib import Path

DB_PATH = Path(__file__).resolve().parent.parent / "agv.db"
_lock = threading.RLock()
_c = sqlite3.connect(DB_PATH, check_same_thread=False)
_c.row_factory = sqlite3.Row
# The robot waits for each photo reply. Do not wait for the disk on every write.
_c.execute("PRAGMA journal_mode=WAL")
_c.execute("PRAGMA synchronous=OFF")

def q(sql, args=(), one=False):
    with _lock:
        cur = _c.execute(sql, args); _c.commit()
        rows = [dict(r) for r in cur.fetchall()]
    return (rows[0] if rows else None) if one else rows

SCHEMA = """
CREATE TABLE IF NOT EXISTS tasks(id TEXT PRIMARY KEY, color TEXT, destination TEXT, description TEXT, source_area TEXT,
  tag_pattern TEXT, status TEXT, created_at REAL, completed_at REAL, ident_result TEXT, box_id TEXT, failure_reason TEXT,
  relative_location TEXT DEFAULT 'Front', device_state TEXT DEFAULT 'NOT_QUEUED', capture_id TEXT,
  capture_claimed_at REAL, capture_count INTEGER NOT NULL DEFAULT 0, captured_at REAL,
  original_image_path TEXT, annotated_image_path TEXT, vision_result TEXT, device_error TEXT, vision_updated_at REAL);
CREATE TABLE IF NOT EXISTS identifications(id INTEGER PRIMARY KEY AUTOINCREMENT, task_id TEXT, box_id TEXT, detected_color TEXT,
  detected_pattern TEXT, confidence REAL, result TEXT, created_at REAL, details TEXT);
CREATE TABLE IF NOT EXISTS task_history(id INTEGER PRIMARY KEY AUTOINCREMENT, task_id TEXT, ts REAL, event TEXT);
CREATE TABLE IF NOT EXISTS frames(id INTEGER PRIMARY KEY AUTOINCREMENT, task_id TEXT, ts REAL, image TEXT,
  bearing REAL, share REAL, matches INTEGER);
"""
def init():
    with _lock: _c.executescript(SCHEMA)
    if not any(r['name']=='action' for r in q("PRAGMA table_info(tasks)")):
        q("ALTER TABLE tasks ADD COLUMN action TEXT DEFAULT 'check'")

def claim_next_device_task(capture_id, now, lease_seconds):
    """Atomically lease one task so concurrent ESP32 polls cannot claim it twice."""
    with _lock:
        _c.execute("BEGIN IMMEDIATE")
        try:
            _c.execute(
                "UPDATE tasks SET device_state='PENDING_CAPTURE', capture_id=NULL, capture_claimed_at=NULL "
                "WHERE status='pending' AND action='check' AND device_state='CAPTURING' AND capture_claimed_at < ?",
                (now - lease_seconds,)
            )
            row = _c.execute(
                "SELECT * FROM tasks WHERE status='pending' AND action IN ('check','deliver','pick','release') AND device_state='PENDING_CAPTURE' "
                "ORDER BY created_at, id LIMIT 1"
            ).fetchone()
            if row is None:
                _c.commit()
                return None
            updated = _c.execute(
                "UPDATE tasks SET device_state='CAPTURING', capture_id=?, capture_claimed_at=?, "
                "capture_count=capture_count+1, device_error=NULL WHERE id=? AND device_state='PENDING_CAPTURE'",
                (capture_id, now, row["id"])
            )
            if updated.rowcount != 1:
                _c.rollback()
                return None
            claimed = _c.execute("SELECT * FROM tasks WHERE id=?", (row["id"],)).fetchone()
            _c.commit()
            return dict(claimed)
        except Exception:
            _c.rollback()
            raise

def begin_device_processing(task_id, capture_id, now, image_path):
    with _lock:
        cur = _c.execute(
            "UPDATE tasks SET device_state='PROCESSING', captured_at=?, original_image_path=?, "
            "annotated_image_path=NULL, vision_result=NULL, ident_result=NULL, device_error=NULL "
            "WHERE id=? AND status='active' AND device_state IN "
            "('CAPTURING','NO_MATCH','NO_BOXES_DETECTED','MATCH_FOUND','MULTIPLE_MATCHES') AND capture_id=?",
            (now, image_path, task_id, capture_id)
        )
        _c.commit()
        return cur.rowcount == 1

def begin_manual_processing(task_id, now, image_path):
    with _lock:
        cur = _c.execute(
            "UPDATE tasks SET device_state='PROCESSING', captured_at=?, original_image_path=?, device_error=NULL, "
            "annotated_image_path=NULL, vision_result=NULL, ident_result=NULL "
            "WHERE id=? AND status='pending' AND device_state NOT IN ('CAPTURING','PROCESSING')",
            (now, image_path, task_id)
        )
        _c.commit()
        return cur.rowcount == 1
