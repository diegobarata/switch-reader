from __future__ import annotations

import logging
import os
import secrets
import socket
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


def read_local_env(env_path: Path) -> dict[str, str]:
    values: dict[str, str] = {}
    if not env_path.exists():
        return values
    try:
        for raw_line in env_path.read_text(encoding="utf-8-sig").splitlines():
            line = raw_line.strip()
            if not line or line.startswith("#") or "=" not in line:
                continue
            k, v = line.split("=", 1)
            key = k.strip()
            val = v.strip()
            if len(val) >= 2 and ((val[0] == '"' and val[-1] == '"') or (val[0] == "'" and val[-1] == "'")):
                val = val[1:-1]
            if key:
                values[key] = val
    except OSError:
        pass
    return values


def resolve_configured_password(server_root: Path, data_dir: Path) -> str | None:
    # 1) Variáveis de ambiente explícitas
    for var in ("SENHA", "SWITCH_READER_PASSWORD", "SWITCH_READER_API_KEY"):
        val = os.getenv(var, "").strip()
        if val:
            return val

    # 2) Arquivo local server/.env (ignorado pelo Git — senha fixa do usuário)
    env_map = read_local_env(server_root / ".env")
    for var in ("SENHA", "SWITCH_READER_PASSWORD", "SWITCH_READER_API_KEY"):
        val = env_map.get(var, "").strip()
        if val:
            return val

    # 3) Fallback: arquivo data/.api_key
    key_file = data_dir / ".api_key"
    if key_file.exists():
        try:
            stored = key_file.read_text(encoding="utf-8-sig").strip()
            if stored:
                return stored
        except OSError:
            pass

    return None


def detect_lan_ip() -> str:
    try:
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
            s.connect(("192.168.1.1", 80))
            ip = s.getsockname()[0]
            if ip and not ip.startswith("127."):
                return ip
    except OSError:
        pass
    try:
        hostname = socket.gethostname()
        ip = socket.gethostbyname(hostname)
        if ip and not ip.startswith("127."):
            return ip
    except OSError:
        pass
    return "127.0.0.1"


def _load_or_create_api_key(server_root: Path, data_dir: Path) -> str:
    configured = resolve_configured_password(server_root, data_dir)
    if configured:
        return configured

    key_file = data_dir / ".api_key"
    generated = secrets.token_urlsafe(24)
    key_file.write_text(generated, encoding="utf-8")
    logger.warning(
        "Nenhuma SENHA definida em server/.env. Chave temporária gerada em %s",
        key_file,
    )
    return generated


def load_settings() -> Settings:
    server_root = Path(__file__).resolve().parent.parent
    env_map = read_local_env(server_root / ".env")

    def get_cfg(name: str, default: str) -> str:
        val = os.getenv(name, "").strip()
        if val:
            return val
        return env_map.get(name, "").strip() or default

    raw_data_dir = get_cfg("SWITCH_READER_DATA_DIR", "")
    data_dir = Path(raw_data_dir) if raw_data_dir else server_root / "data"
    books_dir = data_dir / "books"
    covers_dir = data_dir / "covers"
    conversions_dir = data_dir / "conversions"

    for directory in (data_dir, books_dir, covers_dir, conversions_dir):
        directory.mkdir(parents=True, exist_ok=True)

    ttl_hours = int(get_cfg("SWITCH_READER_CONVERSION_TTL_HOURS", "24"))
    max_upload_mb = int(get_cfg("SWITCH_READER_MAX_UPLOAD_MB", "100"))

    return Settings(
        data_dir=data_dir,
        books_dir=books_dir,
        covers_dir=covers_dir,
        conversions_dir=conversions_dir,
        db_path=data_dir / "server.db",
        api_key=_load_or_create_api_key(server_root, data_dir),
        host=get_cfg("SWITCH_READER_HOST", "0.0.0.0"),
        port=int(get_cfg("SWITCH_READER_PORT", "8080")),
        conversion_ttl_hours=max(1, ttl_hours),
        max_upload_bytes=max(1, max_upload_mb) * 1024 * 1024,
        static_dir=Path(__file__).resolve().parent / "static",
    )
