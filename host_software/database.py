import struct
import sqlite3
import threading
import time
import os
from datetime import datetime

DB_PATH = os.path.join(os.path.dirname(__file__), "vibration_data.db")

_lock = threading.Lock()


def _get_conn():
    conn = sqlite3.connect(DB_PATH, check_same_thread=False)
    conn.execute("PRAGMA journal_mode=WAL")
    return conn


def init_db():
    conn = _get_conn()
    conn.execute("""
        CREATE TABLE IF NOT EXISTS feature_records (
            id          INTEGER PRIMARY KEY AUTOINCREMENT,
            timestamp   TEXT NOT NULL,
            address     INTEGER,
            seq_num     INTEGER,
            rms         REAL,
            peak        REAL,
            pk_pk       REAL,
            kurtosis    REAL,
            battery     INTEGER,
            alarm_status INTEGER,
            sample_rate INTEGER,
            axis_mode   INTEGER
        )
    """)
    conn.execute("""
        CREATE TABLE IF NOT EXISTS raw_records (
            id          INTEGER PRIMARY KEY AUTOINCREMENT,
            timestamp   TEXT NOT NULL,
            address     INTEGER,
            seq_num     INTEGER,
            sample_rate INTEGER,
            axis_mode   INTEGER,
            data_blob   BLOB
        )
    """)
    conn.execute("""
        CREATE INDEX IF NOT EXISTS idx_feature_ts ON feature_records(timestamp)
    """)
    conn.execute("""
        CREATE INDEX IF NOT EXISTS idx_feature_addr ON feature_records(address)
    """)
    conn.commit()
    conn.close()
    print("[DB] 数据库初始化完成")


def insert_feature(address, seq_num, rms, peak, pk_pk, kurtosis,
                   battery, alarm_status, sample_rate, axis_mode):
    with _lock:
        conn = _get_conn()
        conn.execute("""
            INSERT INTO feature_records
            (timestamp, address, seq_num, rms, peak, pk_pk, kurtosis,
             battery, alarm_status, sample_rate, axis_mode)
            VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
        """, (
            datetime.now().strftime("%Y-%m-%d %H:%M:%S.%f"),
            address, seq_num, rms, peak, pk_pk, kurtosis,
            battery, alarm_status, sample_rate, axis_mode
        ))
        conn.commit()
        conn.close()


def insert_raw(address, seq_num, sample_rate, axis_mode, data_blob):
    with _lock:
        conn = _get_conn()
        conn.execute("""
            INSERT INTO raw_records
            (timestamp, address, seq_num, sample_rate, axis_mode, data_blob)
            VALUES (?, ?, ?, ?, ?, ?)
        """, (
            datetime.now().strftime("%Y-%m-%d %H:%M:%S.%f"),
            address, seq_num, sample_rate, axis_mode, data_blob
        ))
        conn.commit()
        conn.close()


def get_latest_features(address=None, limit=100):
    conn = _get_conn()
    if address is not None:
        rows = conn.execute("""
            SELECT * FROM feature_records
            WHERE address = ?
            ORDER BY id DESC LIMIT ?
        """, (address, limit)).fetchall()
    else:
        rows = conn.execute("""
            SELECT * FROM feature_records
            ORDER BY id DESC LIMIT ?
        """, (limit,)).fetchall()
    conn.close()
    return rows


def get_feature_history(address, hours=24):
    conn = _get_conn()
    cutoff = datetime.now().strftime("%Y-%m-%d %H:%M:%S")
    rows = conn.execute("""
        SELECT timestamp, rms, peak, pk_pk, kurtosis, alarm_status
        FROM feature_records
        WHERE address = ? AND timestamp >= datetime('now', ?)
        ORDER BY id ASC
    """, (address, f"-{hours} hours")).fetchall()
    conn.close()
    return rows


def get_all_device_addresses():
    conn = _get_conn()
    rows = conn.execute("""
        SELECT DISTINCT address FROM feature_records
    """).fetchall()
    conn.close()
    return [r[0] for r in rows]


def get_device_latest(address):
    conn = _get_conn()
    row = conn.execute("""
        SELECT * FROM feature_records
        WHERE address = ?
        ORDER BY id DESC LIMIT 1
    """, (address,)).fetchone()
    conn.close()
    return row
