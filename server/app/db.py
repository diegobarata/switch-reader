from __future__ import annotations

import logging
import sqlite3
from contextlib import contextmanager
from datetime import datetime, timezone
from pathlib import Path
from typing import Iterator

logger = logging.getLogger("switch_reader.db")

SCHEMA_SQL = """
CREATE TABLE IF NOT EXISTS books (
    id              TEXT PRIMARY KEY,
    title           TEXT NOT NULL,
    author          TEXT NOT NULL DEFAULT 'Desconhecido',
    language        TEXT DEFAULT 'pt-BR',
    description     TEXT DEFAULT '',
    tags            TEXT DEFAULT '',
    file_path       TEXT NOT NULL,
    file_size       INTEGER NOT NULL,
    sha256          TEXT NOT NULL UNIQUE,
    cover_path      TEXT,
    chapter_count   INTEGER DEFAULT 0,
    created_at      TEXT NOT NULL,
    updated_at      TEXT NOT NULL
);

CREATE TABLE IF NOT EXISTS reading_progress (
    book_id         TEXT PRIMARY KEY REFERENCES books(id) ON DELETE CASCADE,
    chapter_idx     INTEGER NOT NULL DEFAULT 0,
    char_offset     INTEGER NOT NULL DEFAULT 0,
    percent         REAL NOT NULL DEFAULT 0.0,
    updated_at      TEXT NOT NULL
);

CREATE TABLE IF NOT EXISTS highlights (
    uuid            TEXT PRIMARY KEY,
    book_id         TEXT NOT NULL REFERENCES books(id) ON DELETE CASCADE,
    chapter_idx     INTEGER NOT NULL,
    start_char      INTEGER NOT NULL,
    end_char        INTEGER NOT NULL,
    color_id        INTEGER NOT NULL DEFAULT 0,
    quote_text      TEXT NOT NULL,
    note            TEXT DEFAULT '',
    deleted         INTEGER NOT NULL DEFAULT 0,
    created_at      TEXT NOT NULL,
    updated_at      TEXT NOT NULL
);

CREATE INDEX IF NOT EXISTS idx_highlights_book ON highlights(book_id, chapter_idx);
CREATE INDEX IF NOT EXISTS idx_highlights_updated ON highlights(updated_at);

CREATE TABLE IF NOT EXISTS conversion_jobs (
    id              TEXT PRIMARY KEY,
    original_name   TEXT NOT NULL,
    source_format   TEXT NOT NULL,
    title           TEXT NOT NULL,
    author          TEXT NOT NULL DEFAULT 'Desconhecido',
    epub_path       TEXT NOT NULL,
    cover_path      TEXT,
    file_size       INTEGER NOT NULL,
    chapter_count   INTEGER NOT NULL DEFAULT 0,
    warnings_json   TEXT NOT NULL DEFAULT '[]',
    created_at      TEXT NOT NULL,
    expires_at      TEXT NOT NULL
);
"""


def utc_now_iso() -> str:
    return datetime.now(timezone.utc).isoformat(timespec="seconds").replace("+00:00", "Z")


def parse_iso_utc(value: str | None) -> datetime:
    if not value:
        return datetime.fromtimestamp(0, tz=timezone.utc)
    normalized = value.strip()
    if normalized.endswith("Z"):
        normalized = normalized[:-1] + "+00:00"
    try:
        dt = datetime.fromisoformat(normalized)
        if dt.tzinfo is None:
            dt = dt.replace(tzinfo=timezone.utc)
        return dt.astimezone(timezone.utc)
    except ValueError:
        return datetime.fromtimestamp(0, tz=timezone.utc)


def init_db(db_path: Path) -> None:
    db_path.parent.mkdir(parents=True, exist_ok=True)
    with sqlite3.connect(str(db_path), timeout=30.0) as conn:
        conn.execute("PRAGMA journal_mode = WAL;")
        conn.execute("PRAGMA foreign_keys = ON;")
        conn.executescript(SCHEMA_SQL)
        conn.commit()


@contextmanager
def get_conn(db_path: Path) -> Iterator[sqlite3.Connection]:
    conn = sqlite3.connect(str(db_path), timeout=30.0)
    conn.row_factory = sqlite3.Row
    conn.execute("PRAGMA foreign_keys = ON;")
    try:
        yield conn
        conn.commit()
    except Exception:
        conn.rollback()
        raise
    finally:
        conn.close()


def cleanup_expired_conversions(db_path: Path) -> int:
    now = datetime.now(timezone.utc)
    removed = 0
    with get_conn(db_path) as conn:
        rows = conn.execute(
            "SELECT id, epub_path, cover_path, expires_at FROM conversion_jobs"
        ).fetchall()
        expired_ids: list[str] = []
        for row in rows:
            if parse_iso_utc(row["expires_at"]) <= now:
                for path_str in (row["epub_path"], row["cover_path"]):
                    if path_str:
                        p = Path(path_str)
                        try:
                            if p.exists():
                                p.unlink()
                        except OSError as exc:
                            logger.warning("Falha ao apagar arquivo expirado %s: %s", p, exc)
                expired_ids.append(row["id"])
        for job_id in expired_ids:
            conn.execute("DELETE FROM conversion_jobs WHERE id = ?", (job_id,))
            removed += 1
    return removed
