from __future__ import annotations

import hmac

from fastapi import HTTPException, Query, Request, status


def _extract_bearer(request: Request) -> str | None:
    auth_header = request.headers.get("Authorization", "")
    if not auth_header:
        return None
    parts = auth_header.split(" ", 1)
    if len(parts) != 2 or parts[0].lower() != "bearer":
        return None
    return parts[1].strip() or None


def _verify_key(candidate: str | None, expected: str) -> None:
    if not candidate or not hmac.compare_digest(candidate.encode("utf-8"), expected.encode("utf-8")):
        raise HTTPException(
            status_code=status.HTTP_401_UNAUTHORIZED,
            detail="API key inválida ou ausente. Informe 'Authorization: Bearer <API_KEY>'.",
            headers={"WWW-Authenticate": "Bearer"},
        )


def require_api_key(request: Request) -> str:
    expected: str = request.app.state.settings.api_key
    token = _extract_bearer(request)
    _verify_key(token, expected)
    return token  # type: ignore[return-value]


def require_api_key_or_query(
    request: Request,
    token: str | None = Query(default=None, alias="token"),
) -> str:
    expected: str = request.app.state.settings.api_key
    candidate = _extract_bearer(request) or (token.strip() if token else None)
    _verify_key(candidate, expected)
    return candidate  # type: ignore[return-value]
