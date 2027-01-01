"""Bounded private alarm archive. All database work runs off the HTTP loop."""

import json
import os
import sqlite3
import time
from contextlib import closing, contextmanager
from pathlib import Path

MAX_ALERTS = 100
RETENTION_MS = 7 * 86400_000
MAX_DEVICES = 16
COLUMNS = "id, kind, created_ms, count, image IS NOT NULL AS has_image"


def now_ms():
    return time.time_ns() // 1_000_000


def _item(row):
    return {**row, "has_image": bool(row["has_image"])}


class History:
    def __init__(self, folder: Path):
        if os.name == "posix" and (folder.stat().st_uid != os.geteuid()
                                   or folder.stat().st_mode & 0o077):
            raise ValueError("Alerts need a private state directory owned by this user (0700)")
        self.path = folder / "alerts.sqlite3"
        self.path.touch(mode=0o600, exist_ok=True)
        with self._open() as db:
            db.executescript("""
                CREATE TABLE IF NOT EXISTS alerts (
                    id INTEGER PRIMARY KEY AUTOINCREMENT,
                    kind TEXT NOT NULL,
                    created_ms INTEGER NOT NULL,
                    count INTEGER NOT NULL,
                    image BLOB
                );
                CREATE TABLE IF NOT EXISTS devices (
                    device TEXT PRIMARY KEY,
                    endpoint TEXT UNIQUE NOT NULL,
                    keys TEXT NOT NULL
                );
            """)
        self.prune()

    @contextmanager
    def _open(self):
        with closing(sqlite3.connect(self.path, timeout=2)) as db, db:
            db.row_factory = sqlite3.Row
            db.execute("PRAGMA secure_delete = ON")
            yield db

    def prune(self):
        with self._open() as db:
            db.execute("DELETE FROM alerts WHERE created_ms <= ?", (now_ms() - RETENTION_MS,))

    def record(self, kind, stamp, count, jpeg):
        with self._open() as db:
            cursor = db.execute("INSERT INTO alerts(kind, created_ms, count, image) VALUES (?,?,?,?)",
                                (kind, stamp, count, jpeg))
            db.execute("""DELETE FROM alerts WHERE created_ms <= ? OR id IN
                          (SELECT id FROM alerts ORDER BY id DESC LIMIT -1 OFFSET ?)""",
                       (now_ms() - RETENTION_MS, MAX_ALERTS))
            return dict(id=cursor.lastrowid, kind=kind, created_ms=stamp,
                        count=count, has_image=jpeg is not None)

    def page(self, before, limit):
        with self._open() as db:
            rows = db.execute(f"""SELECT {COLUMNS} FROM alerts WHERE id < ? AND created_ms > ?
                                  ORDER BY id DESC LIMIT ?""",
                              (before, now_ms() - RETENTION_MS, limit + 1)).fetchall()
            return {"items": [_item(row) for row in rows[:limit]], "has_more": len(rows) > limit}

    def image(self, number):
        with self._open() as db:
            row = db.execute("SELECT image FROM alerts WHERE id = ? AND created_ms > ?",
                             (number, now_ms() - RETENTION_MS,)).fetchone()
            return row[0] if row else None

    def subscribe(self, device, endpoint, keys):
        with self._open() as db:
            db.execute("BEGIN IMMEDIATE")
            db.execute("DELETE FROM devices WHERE device = ? OR endpoint = ?", (device, endpoint))
            if db.execute("SELECT COUNT(*) FROM devices").fetchone()[0] >= MAX_DEVICES:
                return False
            db.execute("INSERT INTO devices VALUES (?,?,?)", (device, endpoint, json.dumps(keys)))
            return True

    def unsubscribe(self, device, endpoint=None):
        with self._open() as db:
            db.execute("DELETE FROM devices WHERE device = ? AND (? IS NULL OR endpoint = ?)",
                       (device, endpoint, endpoint))

    def subscribed(self, device):
        with self._open() as db:
            return db.execute("SELECT 1 FROM devices WHERE device = ?", (device,)).fetchone() is not None

    def devices(self):
        with self._open() as db:
            return [(row["device"], {"endpoint": row["endpoint"], "keys": json.loads(row["keys"])})
                    for row in db.execute("SELECT * FROM devices")]
