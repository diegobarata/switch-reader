from __future__ import annotations

import json
import re
import sqlite3
import tempfile
import unicodedata
import uuid
from contextlib import asynccontextmanager
from datetime import datetime, timedelta, timezone
from pathlib import Path
from typing import Any
from urllib.parse import quote

from fastapi import Depends, FastAPI, File, Form, HTTPException, Query, Request, UploadFile, status
from fastapi.responses import FileResponse, PlainTextResponse, RedirectResponse, Response, StreamingResponse
from fastapi.staticfiles import StaticFiles
from pydantic import BaseModel, Field

from .auth import require_api_key, require_api_key_or_query
from .config import Settings, detect_lan_ip, load_settings
from .converter import ConversionOptions, convert_to_epub
from .db import cleanup_expired_conversions, get_conn, init_db, parse_iso_utc, utc_now_iso
from .epub_meta import get_epub_chapter_preview, parse_epub_metadata
from .export_md import render_highlights_markdown


class ProgressUpdate(BaseModel):
    chapter_idx: int = Field(ge=0)
    char_offset: int = Field(ge=0)
    percent: float = Field(ge=0.0, le=100.0)
    updated_at: str | None = None


class HighlightItem(BaseModel):
    uuid: str = Field(min_length=1, max_length=128)
    chapter_idx: int = Field(ge=0)
    start_char: int = Field(ge=0)
    end_char: int = Field(ge=0)
    color_id: int = Field(default=0, ge=0, le=3)
    quote_text: str
    note: str = ""
    deleted: int | bool = 0
    created_at: str | None = None
    updated_at: str | None = None


class HighlightsSyncRequest(BaseModel):
    items: list[HighlightItem] = Field(default_factory=list)
    since: str | None = None


class BookPatchRequest(BaseModel):
    title: str | None = None
    author: str | None = None
    language: str | None = None
    description: str | None = None
    tags: str | None = None


def _safe_filename(name: str, default_stem: str = "livro") -> str:
    stem = Path(name).stem.strip() or default_stem
    stem = re.sub(r'[<>:"/\\|?*\x00-\x1f]+', "_", stem)
    stem = re.sub(r"\s+", " ", stem).strip(" .")
    return (stem or default_stem)[:80]


def _content_disposition_header(filename: str) -> str:
    ascii_fallback = (
        unicodedata.normalize("NFKD", filename).encode("ascii", "ignore").decode("ascii").strip()
    )
    ascii_fallback = re.sub(r'["\\\r\n]+', "_", ascii_fallback) or "arquivo"
    utf8_encoded = quote(filename, safe="")
    return f"attachment; filename=\"{ascii_fallback}\"; filename*=UTF-8''{utf8_encoded}"


def _serialize_book(row: sqlite3.Row, progress: sqlite3.Row | None = None, highlight_count: int = 0) -> dict[str, Any]:
    return {
        "id": row["id"],
        "title": row["title"],
        "author": row["author"],
        "language": row["language"] or "pt-BR",
        "description": row["description"] or "",
        "tags": row["tags"] or "",
        "file_size": int(row["file_size"]),
        "sha256": row["sha256"],
        "has_cover": bool(row["cover_path"] and Path(row["cover_path"]).exists()),
        "chapter_count": int(row["chapter_count"] or 0),
        "highlight_count": int(highlight_count),
        "progress": (
            {
                "chapter_idx": int(progress["chapter_idx"]),
                "char_offset": int(progress["char_offset"]),
                "percent": float(progress["percent"]),
                "updated_at": progress["updated_at"],
            }
            if progress is not None
            else None
        ),
        "created_at": row["created_at"],
        "updated_at": row["updated_at"],
    }


def _serialize_job(row: sqlite3.Row) -> dict[str, Any]:
    try:
        warnings = json.loads(row["warnings_json"] or "[]")
    except json.JSONDecodeError:
        warnings = []
    return {
        "id": row["id"],
        "original_name": row["original_name"],
        "source_format": row["source_format"],
        "title": row["title"],
        "author": row["author"],
        "file_size": int(row["file_size"]),
        "chapter_count": int(row["chapter_count"]),
        "has_cover": bool(row["cover_path"] and Path(row["cover_path"]).exists()),
        "warnings": warnings,
        "created_at": row["created_at"],
        "expires_at": row["expires_at"],
    }


async def _save_upload_with_limit(upload: UploadFile, dest: Path, max_bytes: int) -> int:
    total = 0
    with dest.open("wb") as out:
        while True:
            chunk = await upload.read(65536)
            if not chunk:
                break
            total += len(chunk)
            if total > max_bytes:
                raise HTTPException(
                    status_code=status.HTTP_413_REQUEST_ENTITY_TOO_LARGE,
                    detail=f"Arquivo excede o limite máximo de {max_bytes // (1024 * 1024)} MB.",
                )
            out.write(chunk)
    return total


def _file_range_response(path: Path, filename: str, sha256: str, range_header: str | None) -> Response:
    file_size = path.stat().st_size
    headers = {
        "Accept-Ranges": "bytes",
        "X-SHA256": sha256,
        "Content-Disposition": _content_disposition_header(filename),
    }

    start = 0
    end = file_size - 1
    status_code = status.HTTP_200_OK

    if range_header and range_header.strip().lower().startswith("bytes="):
        spec = range_header.strip()[6:].split(",", 1)[0].strip()
        if "-" in spec:
            start_s, end_s = spec.split("-", 1)
            try:
                if start_s == "":
                    suffix = int(end_s)
                    start = max(0, file_size - suffix)
                    end = file_size - 1
                else:
                    start = int(start_s)
                    end = int(end_s) if end_s else file_size - 1
            except ValueError as exc:
                raise HTTPException(status_code=416, detail="Cabeçalho Range inválido.") from exc
            if start < 0 or end >= file_size or start > end:
                raise HTTPException(
                    status_code=status.HTTP_416_REQUESTED_RANGE_NOT_SATISFIABLE,
                    detail="Intervalo solicitado fora do tamanho do arquivo.",
                    headers={"Content-Range": f"bytes */{file_size}"},
                )
            status_code = status.HTTP_206_PARTIAL_CONTENT
            headers["Content-Range"] = f"bytes {start}-{end}/{file_size}"

    content_length = end - start + 1
    headers["Content-Length"] = str(content_length)

    def iter_file():
        remaining = content_length
        with path.open("rb") as f:
            f.seek(start)
            while remaining > 0:
                chunk = f.read(min(65536, remaining))
                if not chunk:
                    break
                remaining -= len(chunk)
                yield chunk

    return StreamingResponse(
        iter_file(),
        status_code=status_code,
        media_type="application/epub+zip",
        headers=headers,
    )


def create_app(custom_settings: Settings | None = None) -> FastAPI:
    settings = custom_settings or load_settings()

    @asynccontextmanager
    async def lifespan(_app: FastAPI):
        init_db(settings.db_path)
        cleanup_expired_conversions(settings.db_path)
        yield

    app = FastAPI(
        title="Switch Reader Server",
        version="2.1.0",
        lifespan=lifespan,
    )
    app.state.settings = settings

    if settings.static_dir.exists():
        app.mount("/static", StaticFiles(directory=str(settings.static_dir)), name="static")

    @app.get("/", include_in_schema=False)
    def root() -> RedirectResponse:
        return RedirectResponse(url="/admin", status_code=302)

    @app.get("/admin", include_in_schema=False)
    def admin_panel() -> FileResponse:
        index_path = settings.static_dir / "index.html"
        if not index_path.exists():
            raise HTTPException(status_code=404, detail="Painel web não encontrado.")
        return FileResponse(index_path)

    # ------------------------------------------------------------------
    # Saúde / Autenticação
    # ------------------------------------------------------------------
    @app.get("/api/v1/health")
    def health() -> dict[str, Any]:
        lan_ip = detect_lan_ip()
        return {
            "status": "ok",
            "service": "switch-reader-server",
            "version": app.version,
            "lan_url": f"http://{lan_ip}:{settings.port}",
            "timestamp": utc_now_iso(),
        }

    # ------------------------------------------------------------------
    # Biblioteca (Switch Client + Admin)
    # ------------------------------------------------------------------
    @app.get("/api/v1/books", dependencies=[Depends(require_api_key)])
    def list_books(
        q: str | None = Query(default=None),
        tag: str | None = Query(default=None),
        updated_after: str | None = Query(default=None),
        limit: int = Query(default=100, ge=1, le=500),
        offset: int = Query(default=0, ge=0),
    ) -> dict[str, Any]:
        clauses: list[str] = []
        params: list[Any] = []
        if q and q.strip():
            like = f"%{q.strip()}%"
            clauses.append("(b.title LIKE ? OR b.author LIKE ? OR b.tags LIKE ?)")
            params.extend([like, like, like])
        if tag and tag.strip():
            clauses.append("b.tags LIKE ?")
            params.append(f"%{tag.strip()}%")
        if updated_after and updated_after.strip():
            clauses.append("b.updated_at > ?")
            params.append(updated_after.strip())

        where_sql = f"WHERE {' AND '.join(clauses)}" if clauses else ""
        with get_conn(settings.db_path) as conn:
            total = conn.execute(f"SELECT COUNT(*) FROM books b {where_sql}", params).fetchone()[0]
            rows = conn.execute(
                f"SELECT b.* FROM books b {where_sql} ORDER BY b.created_at DESC LIMIT ? OFFSET ?",
                [*params, limit, offset],
            ).fetchall()
            items = []
            for row in rows:
                prog = conn.execute(
                    "SELECT * FROM reading_progress WHERE book_id = ?", (row["id"],)
                ).fetchone()
                h_count = conn.execute(
                    "SELECT COUNT(*) FROM highlights WHERE book_id = ? AND deleted = 0", (row["id"],)
                ).fetchone()[0]
                items.append(_serialize_book(row, prog, h_count))
        return {"items": items, "total": int(total), "limit": limit, "offset": offset}

    @app.get("/api/v1/books/{book_id}", dependencies=[Depends(require_api_key)])
    def get_book(book_id: str) -> dict[str, Any]:
        with get_conn(settings.db_path) as conn:
            row = conn.execute("SELECT * FROM books WHERE id = ?", (book_id,)).fetchone()
            if row is None:
                raise HTTPException(status_code=404, detail="Livro não encontrado.")
            prog = conn.execute(
                "SELECT * FROM reading_progress WHERE book_id = ?", (book_id,)
            ).fetchone()
            h_count = conn.execute(
                "SELECT COUNT(*) FROM highlights WHERE book_id = ? AND deleted = 0", (book_id,)
            ).fetchone()[0]
        return _serialize_book(row, prog, h_count)

    @app.get("/api/v1/books/{book_id}/cover", dependencies=[Depends(require_api_key_or_query)])
    def get_book_cover(book_id: str) -> FileResponse:
        with get_conn(settings.db_path) as conn:
            row = conn.execute("SELECT cover_path, sha256 FROM books WHERE id = ?", (book_id,)).fetchone()
        if row is None or not row["cover_path"]:
            raise HTTPException(status_code=404, detail="Capa não disponível.")
        cover_path = Path(row["cover_path"])
        if not cover_path.exists():
            raise HTTPException(status_code=404, detail="Arquivo de capa ausente.")
        return FileResponse(
            cover_path,
            media_type="image/jpeg",
            headers={"ETag": f'"{row["sha256"][:16]}"', "Cache-Control": "public, max-age=86400"},
        )

    @app.get("/api/v1/books/{book_id}/download", dependencies=[Depends(require_api_key_or_query)])
    def download_book(book_id: str, request: Request) -> Response:
        with get_conn(settings.db_path) as conn:
            row = conn.execute(
                "SELECT title, file_path, sha256 FROM books WHERE id = ?", (book_id,)
            ).fetchone()
        if row is None:
            raise HTTPException(status_code=404, detail="Livro não encontrado.")
        file_path = Path(row["file_path"])
        if not file_path.exists():
            raise HTTPException(status_code=404, detail="Arquivo EPUB não encontrado no servidor.")
        safe_name = f"{_safe_filename(row['title'])}.epub"
        return _file_range_response(file_path, safe_name, row["sha256"], request.headers.get("range"))

    # ------------------------------------------------------------------
    # Progresso e Grifos
    # ------------------------------------------------------------------
    @app.get("/api/v1/books/{book_id}/progress", dependencies=[Depends(require_api_key)])
    def get_progress(book_id: str) -> dict[str, Any]:
        with get_conn(settings.db_path) as conn:
            if not conn.execute("SELECT 1 FROM books WHERE id = ?", (book_id,)).fetchone():
                raise HTTPException(status_code=404, detail="Livro não encontrado.")
            row = conn.execute(
                "SELECT * FROM reading_progress WHERE book_id = ?", (book_id,)
            ).fetchone()
        if row is None:
            return {"book_id": book_id, "chapter_idx": 0, "char_offset": 0, "percent": 0.0, "updated_at": None}
        return {
            "book_id": row["book_id"],
            "chapter_idx": int(row["chapter_idx"]),
            "char_offset": int(row["char_offset"]),
            "percent": float(row["percent"]),
            "updated_at": row["updated_at"],
        }

    @app.put("/api/v1/books/{book_id}/progress", dependencies=[Depends(require_api_key)])
    def update_progress(book_id: str, payload: ProgressUpdate) -> dict[str, Any]:
        incoming_ts = payload.updated_at or utc_now_iso()
        incoming_dt = parse_iso_utc(incoming_ts)

        with get_conn(settings.db_path) as conn:
            if not conn.execute("SELECT 1 FROM books WHERE id = ?", (book_id,)).fetchone():
                raise HTTPException(status_code=404, detail="Livro não encontrado.")
            existing = conn.execute(
                "SELECT * FROM reading_progress WHERE book_id = ?", (book_id,)
            ).fetchone()
            if existing is None or incoming_dt >= parse_iso_utc(existing["updated_at"]):
                conn.execute(
                    """
                    INSERT INTO reading_progress (book_id, chapter_idx, char_offset, percent, updated_at)
                    VALUES (?, ?, ?, ?, ?)
                    ON CONFLICT(book_id) DO UPDATE SET
                        chapter_idx = excluded.chapter_idx,
                        char_offset = excluded.char_offset,
                        percent = excluded.percent,
                        updated_at = excluded.updated_at
                    """,
                    (book_id, payload.chapter_idx, payload.char_offset, payload.percent, incoming_ts),
                )
            final_row = conn.execute(
                "SELECT * FROM reading_progress WHERE book_id = ?", (book_id,)
            ).fetchone()

        return {
            "book_id": final_row["book_id"],
            "chapter_idx": int(final_row["chapter_idx"]),
            "char_offset": int(final_row["char_offset"]),
            "percent": float(final_row["percent"]),
            "updated_at": final_row["updated_at"],
        }

    @app.get("/api/v1/books/{book_id}/highlights", dependencies=[Depends(require_api_key)])
    def list_highlights(
        book_id: str,
        since: str | None = Query(default=None),
        include_deleted: bool = Query(default=False),
    ) -> dict[str, Any]:
        with get_conn(settings.db_path) as conn:
            if not conn.execute("SELECT 1 FROM books WHERE id = ?", (book_id,)).fetchone():
                raise HTTPException(status_code=404, detail="Livro não encontrado.")
            clauses = ["book_id = ?"]
            params: list[Any] = [book_id]
            if not include_deleted:
                clauses.append("deleted = 0")
            if since:
                clauses.append("updated_at > ?")
                params.append(since)
            rows = conn.execute(
                f"SELECT * FROM highlights WHERE {' AND '.join(clauses)} ORDER BY chapter_idx, start_char",
                params,
            ).fetchall()
        return {"items": [dict(r) for r in rows]}

    @app.post("/api/v1/books/{book_id}/highlights/sync", dependencies=[Depends(require_api_key)])
    def sync_highlights(book_id: str, payload: HighlightsSyncRequest) -> dict[str, Any]:
        now_iso = utc_now_iso()
        applied = 0
        with get_conn(settings.db_path) as conn:
            if not conn.execute("SELECT 1 FROM books WHERE id = ?", (book_id,)).fetchone():
                raise HTTPException(status_code=404, detail="Livro não encontrado.")

            for item in payload.items:
                created_at = item.created_at or now_iso
                updated_at = item.updated_at or now_iso
                existing = conn.execute(
                    "SELECT updated_at, deleted FROM highlights WHERE uuid = ?", (item.uuid,)
                ).fetchone()
                incoming_time = parse_iso_utc(updated_at)
                existing_time = parse_iso_utc(existing["updated_at"]) if existing else None
                if existing_time is None or incoming_time > existing_time or (
                    incoming_time == existing_time and (item.deleted or not existing["deleted"])
                ):
                    conn.execute(
                        """
                        INSERT INTO highlights (
                            uuid, book_id, chapter_idx, start_char, end_char,
                            color_id, quote_text, note, deleted, created_at, updated_at
                        ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
                        ON CONFLICT(uuid) DO UPDATE SET
                            chapter_idx = excluded.chapter_idx,
                            start_char = excluded.start_char,
                            end_char = excluded.end_char,
                            color_id = excluded.color_id,
                            quote_text = excluded.quote_text,
                            note = excluded.note,
                            deleted = excluded.deleted,
                            updated_at = excluded.updated_at
                        """,
                        (
                            item.uuid,
                            book_id,
                            item.chapter_idx,
                            item.start_char,
                            item.end_char,
                            item.color_id,
                            item.quote_text,
                            item.note,
                            1 if item.deleted else 0,
                            created_at,
                            updated_at,
                        ),
                    )
                    applied += 1

            if payload.since:
                rows = conn.execute(
                    "SELECT * FROM highlights WHERE book_id = ? AND updated_at > ? ORDER BY chapter_idx, start_char",
                    (book_id, payload.since),
                ).fetchall()
            else:
                rows = conn.execute(
                    "SELECT * FROM highlights WHERE book_id = ? ORDER BY chapter_idx, start_char",
                    (book_id,),
                ).fetchall()

        return {"applied": applied, "server_time": now_iso, "items": [dict(r) for r in rows]}

    # ------------------------------------------------------------------
    # Admin — Biblioteca / Upload exclusivo de EPUB
    # ------------------------------------------------------------------
    @app.post("/api/v1/admin/books", status_code=status.HTTP_201_CREATED, dependencies=[Depends(require_api_key)])
    async def upload_epub(
        file: UploadFile = File(...),
        title: str | None = Form(default=None),
        author: str | None = Form(default=None),
        tags: str | None = Form(default=None),
        description: str | None = Form(default=None),
    ) -> dict[str, Any]:
        orig_name = file.filename or "livro.epub"
        ext = Path(orig_name).suffix.lower()
        if ext != ".epub":
            raise HTTPException(
                status_code=status.HTTP_400_BAD_REQUEST,
                detail="Esta aba aceita apenas arquivos .epub. Para PDF, MOBI ou AZW3, use a aba 'Conversor PDF / MOBI → EPUB'.",
            )

        book_id = str(uuid.uuid4())
        book_dest = settings.books_dir / f"{book_id}.epub"
        cover_dest = settings.covers_dir / f"{book_id}.jpg"

        try:
            file_size = await _save_upload_with_limit(file, book_dest, settings.max_upload_bytes)
            meta = parse_epub_metadata(book_dest, cover_out_path=cover_dest, fallback_title=Path(orig_name).stem)
        except HTTPException:
            book_dest.unlink(missing_ok=True)
            cover_dest.unlink(missing_ok=True)
            raise
        except ValueError as exc:
            book_dest.unlink(missing_ok=True)
            cover_dest.unlink(missing_ok=True)
            raise HTTPException(status_code=status.HTTP_400_BAD_REQUEST, detail=str(exc)) from exc

        now_iso = utc_now_iso()
        final_title = (title.strip() if title and title.strip() else meta.title)
        final_author = (author.strip() if author and author.strip() else meta.author)
        final_desc = (description.strip() if description and description.strip() else meta.description)
        final_tags = (tags.strip() if tags and tags.strip() else "")
        cover_path_str = str(cover_dest) if meta.has_cover and cover_dest.exists() else None

        try:
            with get_conn(settings.db_path) as conn:
                conn.execute(
                    """
                    INSERT INTO books (
                        id, title, author, language, description, tags,
                        file_path, file_size, sha256, cover_path, chapter_count,
                        created_at, updated_at
                    ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
                    """,
                    (
                        book_id,
                        final_title,
                        final_author,
                        meta.language,
                        final_desc,
                        final_tags,
                        str(book_dest),
                        file_size,
                        meta.sha256,
                        cover_path_str,
                        meta.chapter_count,
                        now_iso,
                        now_iso,
                    ),
                )
                row = conn.execute("SELECT * FROM books WHERE id = ?", (book_id,)).fetchone()
        except sqlite3.IntegrityError as exc:
            book_dest.unlink(missing_ok=True)
            cover_dest.unlink(missing_ok=True)
            raise HTTPException(
                status_code=status.HTTP_409_CONFLICT,
                detail="Este arquivo EPUB já está cadastrado na biblioteca (mesmo SHA-256).",
            ) from exc

        return _serialize_book(row, None, 0)

    @app.patch("/api/v1/admin/books/{book_id}", dependencies=[Depends(require_api_key)])
    def update_book(book_id: str, payload: BookPatchRequest) -> dict[str, Any]:
        updates: dict[str, Any] = {}
        for field_name in ("title", "author", "language", "description", "tags"):
            value = getattr(payload, field_name)
            if value is not None:
                updates[field_name] = value.strip()

        with get_conn(settings.db_path) as conn:
            row = conn.execute("SELECT * FROM books WHERE id = ?", (book_id,)).fetchone()
            if row is None:
                raise HTTPException(status_code=404, detail="Livro não encontrado.")
            if updates:
                updates["updated_at"] = utc_now_iso()
                set_sql = ", ".join(f"{k} = ?" for k in updates.keys())
                conn.execute(f"UPDATE books SET {set_sql} WHERE id = ?", [*updates.values(), book_id])
            row = conn.execute("SELECT * FROM books WHERE id = ?", (book_id,)).fetchone()
            prog = conn.execute("SELECT * FROM reading_progress WHERE book_id = ?", (book_id,)).fetchone()
            h_count = conn.execute(
                "SELECT COUNT(*) FROM highlights WHERE book_id = ? AND deleted = 0", (book_id,)
            ).fetchone()[0]
        return _serialize_book(row, prog, h_count)

    @app.delete("/api/v1/admin/books/{book_id}", dependencies=[Depends(require_api_key)])
    def delete_book(book_id: str) -> dict[str, Any]:
        with get_conn(settings.db_path) as conn:
            row = conn.execute("SELECT file_path, cover_path FROM books WHERE id = ?", (book_id,)).fetchone()
            if row is None:
                raise HTTPException(status_code=404, detail="Livro não encontrado.")
            conn.execute("DELETE FROM books WHERE id = ?", (book_id,))

        for path_str in (row["file_path"], row["cover_path"]):
            if path_str:
                Path(path_str).unlink(missing_ok=True)

        return {"deleted": True, "id": book_id}

    @app.get("/api/v1/admin/books/{book_id}/highlights/export", dependencies=[Depends(require_api_key_or_query)])
    def export_highlights(book_id: str) -> PlainTextResponse:
        with get_conn(settings.db_path) as conn:
            book = conn.execute("SELECT title, author FROM books WHERE id = ?", (book_id,)).fetchone()
            if book is None:
                raise HTTPException(status_code=404, detail="Livro não encontrado.")
            highlights = conn.execute(
                "SELECT * FROM highlights WHERE book_id = ? AND deleted = 0 ORDER BY chapter_idx, start_char",
                (book_id,),
            ).fetchall()

        markdown = render_highlights_markdown(book["title"], book["author"], highlights)
        filename = f"{_safe_filename(book['title'])}-grifos.md"
        return PlainTextResponse(
            content=markdown,
            media_type="text/markdown; charset=utf-8",
            headers={"Content-Disposition": _content_disposition_header(filename)},
        )

    # ------------------------------------------------------------------
    # Admin — Conversor PDF / MOBI / AZW3 -> EPUB (Aba separada)
    # ------------------------------------------------------------------
    @app.post(
        "/api/v1/admin/converter/convert",
        status_code=status.HTTP_201_CREATED,
        dependencies=[Depends(require_api_key)],
    )
    async def convert_document(
        file: UploadFile = File(...),
        title: str | None = Form(default=None),
        author: str | None = Form(default=None),
        detect_chapters: bool = Form(default=True),
        strip_headers_footers: bool = Form(default=True),
        include_cover: bool = Form(default=True),
    ) -> dict[str, Any]:
        cleanup_expired_conversions(settings.db_path)

        orig_name = file.filename or "documento.pdf"
        ext = Path(orig_name).suffix.lower()
        if ext not in (".pdf", ".mobi", ".azw3"):
            raise HTTPException(
                status_code=status.HTTP_400_BAD_REQUEST,
                detail="Formato não suportado. Envie um arquivo .pdf, .mobi ou .azw3.",
            )

        job_id = str(uuid.uuid4())
        epub_dest = settings.conversions_dir / f"{job_id}.epub"
        cover_dest = settings.conversions_dir / f"{job_id}.jpg"

        with tempfile.TemporaryDirectory(prefix="sr_conv_") as tmp_dir:
            src_path = Path(tmp_dir) / f"source{ext}"
            await _save_upload_with_limit(file, src_path, settings.max_upload_bytes)
            try:
                result = convert_to_epub(
                    source_path=src_path,
                    original_filename=orig_name,
                    output_epub_path=epub_dest,
                    cover_out_path=cover_dest,
                    options=ConversionOptions(
                        title=title.strip() if title and title.strip() else None,
                        author=author.strip() if author and author.strip() else None,
                        detect_chapters=detect_chapters,
                        strip_headers_footers=strip_headers_footers,
                        include_cover=include_cover,
                    ),
                )
            except ValueError as exc:
                epub_dest.unlink(missing_ok=True)
                cover_dest.unlink(missing_ok=True)
                raise HTTPException(status_code=status.HTTP_400_BAD_REQUEST, detail=str(exc)) from exc
            except Exception as exc:
                epub_dest.unlink(missing_ok=True)
                cover_dest.unlink(missing_ok=True)
                raise HTTPException(
                    status_code=status.HTTP_500_INTERNAL_SERVER_ERROR,
                    detail=f"Falha ao converter o arquivo: {exc}",
                ) from exc

        now = datetime.now(timezone.utc)
        expires = now + timedelta(hours=settings.conversion_ttl_hours)
        created_iso = now.isoformat(timespec="seconds").replace("+00:00", "Z")
        expires_iso = expires.isoformat(timespec="seconds").replace("+00:00", "Z")
        file_size = epub_dest.stat().st_size
        cover_str = str(cover_dest) if result.has_cover and cover_dest.exists() else None

        with get_conn(settings.db_path) as conn:
            conn.execute(
                """
                INSERT INTO conversion_jobs (
                    id, original_name, source_format, title, author,
                    epub_path, cover_path, file_size, chapter_count,
                    warnings_json, created_at, expires_at
                ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
                """,
                (
                    job_id,
                    orig_name,
                    result.source_format,
                    result.title,
                    result.author,
                    str(epub_dest),
                    cover_str,
                    file_size,
                    result.chapter_count,
                    json.dumps(result.warnings, ensure_ascii=False),
                    created_iso,
                    expires_iso,
                ),
            )
            row = conn.execute("SELECT * FROM conversion_jobs WHERE id = ?", (job_id,)).fetchone()

        return _serialize_job(row)

    @app.get("/api/v1/admin/converter/jobs", dependencies=[Depends(require_api_key)])
    def list_conversion_jobs() -> dict[str, Any]:
        cleanup_expired_conversions(settings.db_path)
        with get_conn(settings.db_path) as conn:
            rows = conn.execute(
                "SELECT * FROM conversion_jobs ORDER BY created_at DESC"
            ).fetchall()
        return {"items": [_serialize_job(r) for r in rows]}

    @app.get("/api/v1/admin/converter/{job_id}/preview", dependencies=[Depends(require_api_key)])
    def preview_converted_epub(
        job_id: str,
        chapter: int = Query(default=0, ge=0),
    ) -> dict[str, Any]:
        cleanup_expired_conversions(settings.db_path)
        with get_conn(settings.db_path) as conn:
            row = conn.execute(
                "SELECT title, author, epub_path FROM conversion_jobs WHERE id = ?", (job_id,)
            ).fetchone()
        if row is None:
            raise HTTPException(status_code=404, detail="Conversão não encontrada ou expirada.")
        epub_path = Path(row["epub_path"])
        if not epub_path.exists():
            raise HTTPException(status_code=404, detail="Arquivo EPUB convertido não encontrado.")
        preview = get_epub_chapter_preview(epub_path, chapter_idx=chapter)
        preview["title"] = row["title"]
        preview["author"] = row["author"]
        preview["job_id"] = job_id
        return preview

    @app.get("/api/v1/admin/converter/{job_id}/cover", dependencies=[Depends(require_api_key_or_query)])
    def get_conversion_cover(job_id: str) -> FileResponse:
        with get_conn(settings.db_path) as conn:
            row = conn.execute("SELECT cover_path FROM conversion_jobs WHERE id = ?", (job_id,)).fetchone()
        if row is None or not row["cover_path"]:
            raise HTTPException(status_code=404, detail="Capa não disponível.")
        cover_path = Path(row["cover_path"])
        if not cover_path.exists():
            raise HTTPException(status_code=404, detail="Arquivo de capa ausente.")
        return FileResponse(cover_path, media_type="image/jpeg")

    @app.get("/api/v1/admin/converter/{job_id}/download", dependencies=[Depends(require_api_key_or_query)])
    def download_converted_epub(job_id: str) -> FileResponse:
        cleanup_expired_conversions(settings.db_path)
        with get_conn(settings.db_path) as conn:
            row = conn.execute("SELECT title, epub_path FROM conversion_jobs WHERE id = ?", (job_id,)).fetchone()
        if row is None:
            raise HTTPException(status_code=404, detail="Conversão não encontrada ou expirada.")
        epub_path = Path(row["epub_path"])
        if not epub_path.exists():
            raise HTTPException(status_code=404, detail="Arquivo EPUB convertido não encontrado.")
        filename = f"{_safe_filename(row['title'])}.epub"
        return FileResponse(
            epub_path,
            media_type="application/epub+zip",
            filename=filename,
        )

    @app.delete("/api/v1/admin/converter/{job_id}", dependencies=[Depends(require_api_key)])
    def delete_conversion_job(job_id: str) -> dict[str, Any]:
        with get_conn(settings.db_path) as conn:
            row = conn.execute(
                "SELECT epub_path, cover_path FROM conversion_jobs WHERE id = ?", (job_id,)
            ).fetchone()
            if row is None:
                raise HTTPException(status_code=404, detail="Conversão não encontrada.")
            conn.execute("DELETE FROM conversion_jobs WHERE id = ?", (job_id,))

        for path_str in (row["epub_path"], row["cover_path"]):
            if path_str:
                Path(path_str).unlink(missing_ok=True)
        return {"deleted": True, "id": job_id}

    return app


app = create_app()
