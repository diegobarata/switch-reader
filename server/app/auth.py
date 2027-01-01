from __future__ import annotations

import hmac
from pathlib import Path

from fastapi import HTTPException, Query, Request, status

from .config import resolve_configured_password


def _extract_bearer(request: Request) -> str | None:
    auth_header = request.headers.get("Authorization", "")
    if not auth_header:
        return None
    parts = auth_header.split(" ", 1)
    if len(parts) != 2 or parts[0].lower() != "bearer":
        return None
    return parts[1].strip() or None


def _resolve_expected_key(request: Request) -> str:
    settings = request.app.state.settings
    server_root = Path(__file__).resolve().parent.parent
    # Se o app estiver usando o diretório real padrão (não um tmp_path de teste), lê server/.env ao vivo
    if settings.data_dir == (server_root / "data"):
        live = resolve_configured_password(server_root, settings.data_dir)
        if live:
            return live
    else:
        key_file: Path = settings.data_dir / ".api_key"
        if key_file.exists():
            try:
                disk_key = key_file.read_text(encoding="utf-8-sig").strip()
                if disk_key:
                    return disk_key
            except OSError:
                pass
    return settings.api_key


def _verify_key(candidate: str | None, expected: str) -> None:
    if not candidate or not hmac.compare_digest(candidate.encode("utf-8"), expected.encode("utf-8")):
        raise HTTPException(
            status_code=status.HTTP_401_UNAUTHORIZED,
            detail="Senha inválida ou ausente.",
            headers={"WWW-Authenticate": "Bearer"},
        )


def require_api_key(request: Request) -> str:
    expected = _resolve_expected_key(request)
    token = _extract_bearer(request)
    _verify_key(token, expected)
    return token  # type: ignore[return-value]


def require_api_key_or_query(
    request: Request,
    token: str | None = Query(default=None, alias="token"),
) -> str:
    expected = _resolve_expected_key(request)
    candidate = _extract_bearer(request) or (token.strip() if token else None)
    _verify_key(candidate, expected)
    return candidate  # type: ignore[return-value]
