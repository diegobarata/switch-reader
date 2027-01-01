from __future__ import annotations

import logging
import os
import secrets
from dataclasses import dataclass
from pathlib import Path

logger = logging.getLogger("switch_reader")


@dataclass(frozen=True)
class Settings:
    data_dir: Path
    books_dir: Path
    covers_dir: Path
    conversions_dir: Path
    db_path: Path
    api_key: str
    host: str
    port: int
    conversion_ttl_hours: int
    max_upload_bytes: int
    static_dir: Path


def _load_or_create_api_key(data_dir: Path) -> str:
    env_key = os.getenv("SWITCH_READER_API_KEY", "").strip()
    if env_key:
        return env_key

    key_file = data_dir / ".api_key"
    if key_file.exists():
        stored = key_file.read_text(encoding="utf-8").strip()
        if stored:
            return stored

    generated = secrets.token_urlsafe(24)
    key_file.write_text(generated, encoding="utf-8")
    logger.warning(
        "SWITCH_READER_API_KEY não definida. Chave gerada automaticamente e salva em %s: %s",
        key_file,
        generated,
    )
    return generated


def load_settings() -> Settings:
    server_root = Path(__file__).resolve().parent.parent
    raw_data_dir = os.getenv("SWITCH_READER_DATA_DIR", "").strip()
    data_dir = Path(raw_data_dir) if raw_data_dir else server_root / "data"
    books_dir = data_dir / "books"
    covers_dir = data_dir / "covers"
    conversions_dir = data_dir / "conversions"

    for directory in (data_dir, books_dir, covers_dir, conversions_dir):
        directory.mkdir(parents=True, exist_ok=True)

    ttl_hours = int(os.getenv("SWITCH_READER_CONVERSION_TTL_HOURS", "24"))
    max_upload_mb = int(os.getenv("SWITCH_READER_MAX_UPLOAD_MB", "100"))

    return Settings(
        data_dir=data_dir,
        books_dir=books_dir,
        covers_dir=covers_dir,
        conversions_dir=conversions_dir,
        db_path=data_dir / "server.db",
        api_key=_load_or_create_api_key(data_dir),
        host=os.getenv("SWITCH_READER_HOST", "0.0.0.0"),
        port=int(os.getenv("SWITCH_READER_PORT", "8080")),
        conversion_ttl_hours=max(1, ttl_hours),
        max_upload_bytes=max(1, max_upload_mb) * 1024 * 1024,
        static_dir=Path(__file__).resolve().parent / "static",
    )
