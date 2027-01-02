from __future__ import annotations

import io
import zipfile
from pathlib import Path

import pymupdf
import pytest
from ebooklib import epub
from fastapi.testclient import TestClient
from PIL import Image

from app.config import Settings
from app.epub_meta import get_epub_chapter_preview, parse_epub_metadata
from app.main import create_app
from test_converter import make_book

TEST_API_KEY = "test-secret-key-123"


def _make_sample_epub(title: str = "Memórias Póstumas", author: str = "Machado de Assis") -> bytes:
    book = epub.EpubBook()
    book.set_identifier("id-sample-001")
    book.set_title(title)
    book.set_language("pt")
    book.add_author(author)

    # Small valid JPEG cover
    cover_buf = io.BytesIO()
    Image.new("RGB", (400, 600), color=(40, 80, 140)).save(cover_buf, format="JPEG")
    book.set_cover("cover.jpg", cover_buf.getvalue())

    c1 = epub.EpubHtml(title="Capítulo 1 — Óbito do Autor", file_name="chap_1.xhtml", lang="pt")
    c1.content = (
        "<h1>Capítulo 1 — Óbito do Autor</h1>"
        "<p>Algum tempo hesitei se devia abrir estas memórias pelo princípio ou pelo fim.</p>"
    ).encode("utf-8")
    c2 = epub.EpubHtml(title="Capítulo 2 — O Emplasto", file_name="chap_2.xhtml", lang="pt")
    c2.content = (
        "<h1>Capítulo 2 — O Emplasto</h1>"
        "<p>A ideia de criar um emplasto anti-hipocondríaco com acentuação: áéíóúãõç.</p>"
    ).encode("utf-8")

    book.add_item(c1)
    book.add_item(c2)
    book.toc = (c1, c2)
    book.add_item(epub.EpubNcx())
    book.add_item(epub.EpubNav())
    book.spine = ["nav", c1, c2]

    buf = io.BytesIO()
    epub.write_epub(buf, book, {})
    return buf.getvalue()


def _make_sample_pdf() -> bytes:
    doc = pymupdf.open()

    p1 = doc.new_page()
    p1.insert_text((72, 90), "Capítulo 1: Introdução ao OLED", fontsize=22)
    p1.insert_text(
        (72, 140),
        "A leitura em telas OLED oferece contraste elevado e conforto noturno. "
        "Testando acentuação em português: ação, coração, café, ônibus, água e você.",
        fontsize=12,
    )
    p1.insert_text((72, 790), "1", fontsize=10)

    p2 = doc.new_page()
    p2.insert_text((72, 90), "Capítulo 2: Tipografia e Grifos", fontsize=22)
    p2.insert_text(
        (72, 140),
        "O formato EPUB permite aumentar ou diminuir a fonte livremente mantendo "
        "todos os grifos ancorados no texto exato em qualquer orientação de tela.",
        fontsize=12,
    )
    p2.insert_text((72, 790), "2", fontsize=10)

    data = doc.tobytes()
    doc.close()
    return data


def _make_blank_pdf() -> bytes:
    doc = pymupdf.open()
    doc.new_page()
    data = doc.tobytes()
    doc.close()
    return data


@pytest.fixture()
def client(tmp_path: Path):
    data_dir = tmp_path / "data"
    for sub in ("books", "covers", "conversions"):
        (data_dir / sub).mkdir(parents=True, exist_ok=True)
    settings = Settings(
        data_dir=data_dir,
        books_dir=data_dir / "books",
        covers_dir=data_dir / "covers",
        conversions_dir=data_dir / "conversions",
        db_path=data_dir / "server.db",
        api_key=TEST_API_KEY,
        host="127.0.0.1",
        port=8080,
        conversion_ttl_hours=24,
        max_upload_bytes=20 * 1024 * 1024,
        static_dir=Path(__file__).resolve().parent.parent / "app" / "static",
    )
    app = create_app(settings)
    with TestClient(app) as c:
        yield c


def _auth() -> dict[str, str]:
    return {"Authorization": f"Bearer {TEST_API_KEY}"}


def test_health_and_auth_guard(client: TestClient):
    r = client.get("/api/v1/health")
    assert r.status_code == 200
    assert r.json()["status"] == "ok"

    assert client.get("/api/v1/books").status_code == 401
    assert client.get("/api/v1/books", headers={"Authorization": "Bearer wrong"}).status_code == 401
    assert client.get("/api/v1/books", headers=_auth()).status_code == 200


def test_admin_static_assets(client: TestClient):
    assert client.get("/admin").status_code == 200
    assert client.get("/static/styles.css").status_code == 200
    assert client.get("/static/app.js").status_code == 200


def test_epub_upload_range_download_patch_delete(client: TestClient):
    # Rejeita PDF na rota exclusiva de EPUB
    bad = client.post(
        "/api/v1/admin/books",
        headers=_auth(),
        files={"file": ("doc.pdf", _make_sample_pdf(), "application/pdf")},
    )
    assert bad.status_code == 400
    assert "Conversor" in bad.json()["detail"]

    epub_bytes = _make_sample_epub()
    up = client.post(
        "/api/v1/admin/books",
        headers=_auth(),
        files={"file": ("memorias.epub", epub_bytes, "application/epub+zip")},
        data={"tags": "clássico, brasil"},
    )
    assert up.status_code == 201, up.text
    book = up.json()
    book_id = book["id"]
    assert book["title"] == "Memórias Póstumas"
    assert book["author"] == "Machado de Assis"
    assert book["has_cover"] is True
    assert book["chapter_count"] >= 2

    # Duplicado (mesmo SHA-256)
    dup = client.post(
        "/api/v1/admin/books",
        headers=_auth(),
        files={"file": ("memorias2.epub", epub_bytes, "application/epub+zip")},
    )
    assert dup.status_code == 409

    # Busca
    found = client.get("/api/v1/books?q=Machado", headers=_auth())
    assert found.status_code == 200
    assert found.json()["total"] == 1

    # Capa 240x360
    cov = client.get(f"/api/v1/books/{book_id}/cover", headers=_auth())
    assert cov.status_code == 200
    assert cov.headers["content-type"] == "image/jpeg"

    # Download completo + X-SHA256
    full = client.get(f"/api/v1/books/{book_id}/download", headers=_auth())
    assert full.status_code == 200
    assert full.content == epub_bytes
    assert full.headers["x-sha256"] == book["sha256"]

    # Download parcial Range
    part = client.get(
        f"/api/v1/books/{book_id}/download",
        headers={**_auth(), "Range": "bytes=0-99"},
    )
    assert part.status_code == 206
    assert len(part.content) == 100
    assert part.headers["content-range"] == f"bytes 0-99/{len(epub_bytes)}"

    # Patch metadados
    patched = client.patch(
        f"/api/v1/admin/books/{book_id}",
        headers=_auth(),
        json={"title": "Memórias Póstumas de Brás Cubas"},
    )
    assert patched.status_code == 200
    assert patched.json()["title"] == "Memórias Póstumas de Brás Cubas"

    # Delete
    deleted = client.delete(f"/api/v1/admin/books/{book_id}", headers=_auth())
    assert deleted.status_code == 200
    assert client.get(f"/api/v1/books/{book_id}", headers=_auth()).status_code == 404


def test_progress_and_highlights_sync_and_export(client: TestClient):
    up = client.post(
        "/api/v1/admin/books",
        headers=_auth(),
        files={"file": ("livro.epub", _make_sample_epub("Livro Teste", "Autor X"), "application/epub+zip")},
    )
    book_id = up.json()["id"]

    # Progresso mais novo vence sobre mais antigo
    r1 = client.put(
        f"/api/v1/books/{book_id}/progress",
        headers=_auth(),
        json={"chapter_idx": 1, "char_offset": 120, "percent": 40.0, "updated_at": "2027-01-01T12:00:00Z"},
    )
    assert r1.status_code == 200
    r2 = client.put(
        f"/api/v1/books/{book_id}/progress",
        headers=_auth(),
        json={"chapter_idx": 0, "char_offset": 10, "percent": 5.0, "updated_at": "2027-01-01T11:00:00Z"},
    )
    assert r2.status_code == 200
    assert r2.json()["percent"] == 40.0

    # Sync highlights: criação
    sync1 = client.post(
        f"/api/v1/books/{book_id}/highlights/sync",
        headers=_auth(),
        json={
            "items": [
                {
                    "uuid": "hl-1",
                    "chapter_idx": 0,
                    "start_char": 5,
                    "end_char": 45,
                    "color_id": 0,
                    "quote_text": "Algum tempo hesitei se devia abrir.",
                    "note": "Ótimo início",
                    "updated_at": "2027-01-01T12:00:00Z",
                },
                {
                    "uuid": "hl-2",
                    "chapter_idx": 1,
                    "start_char": 0,
                    "end_char": 20,
                    "color_id": 2,
                    "quote_text": "Trecho para remover",
                    "updated_at": "2027-01-01T12:00:00Z",
                },
            ]
        },
    )
    assert sync1.status_code == 200
    assert sync1.json()["applied"] == 2

    # Soft delete hl-2
    sync2 = client.post(
        f"/api/v1/books/{book_id}/highlights/sync",
        headers=_auth(),
        json={
            "items": [
                {
                    "uuid": "hl-2",
                    "chapter_idx": 1,
                    "start_char": 0,
                    "end_char": 20,
                    "color_id": 2,
                    "quote_text": "Trecho para remover",
                    "deleted": True,
                    "updated_at": "2027-01-01T12:05:00Z",
                }
            ]
        },
    )
    assert sync2.status_code == 200
    stale = client.post(
        f"/api/v1/books/{book_id}/highlights/sync",
        headers=_auth(),
        json={"items": [{
            "uuid": "hl-2",
            "chapter_idx": 1,
            "start_char": 0,
            "end_char": 20,
            "color_id": 2,
            "quote_text": "Trecho para remover",
            "deleted": False,
            "updated_at": "2027-01-01T12:05:00Z",
        }]},
    )
    assert stale.status_code == 200
    assert stale.json()["applied"] == 0
    assert next(item for item in stale.json()["items"] if item["uuid"] == "hl-2")["deleted"] == 1
    active_hl = client.get(f"/api/v1/books/{book_id}/highlights", headers=_auth()).json()["items"]
    assert len(active_hl) == 1
    assert active_hl[0]["uuid"] == "hl-1"

    # Export Markdown
    md = client.get(f"/api/v1/admin/books/{book_id}/highlights/export", headers=_auth())
    assert md.status_code == 200
    assert "Algum tempo hesitei se devia abrir." in md.text
    assert "Ótimo início" in md.text
    assert "Trecho para remover" not in md.text


def test_converter_pdf_to_epub_preview_and_download(client: TestClient):
    # PDF sem texto deve retornar erro descritivo
    blank_res = client.post(
        "/api/v1/admin/converter/convert",
        headers=_auth(),
        files={"file": ("scan.pdf", _make_blank_pdf(), "application/pdf")},
    )
    assert blank_res.status_code == 400
    assert "escaneado" in blank_res.json()["detail"].lower()

    # PDF com 2 capítulos em português
    conv_res = client.post(
        "/api/v1/admin/converter/convert",
        headers=_auth(),
        files={"file": ("guia-oled.pdf", _make_sample_pdf(), "application/pdf")},
        data={
            "title": "Guia Switch OLED",
            "author": "Autor Teste",
            "detect_chapters": "true",
            "strip_headers_footers": "true",
            "include_cover": "true",
        },
    )
    assert conv_res.status_code == 201, conv_res.text
    job = conv_res.json()
    job_id = job["id"]
    assert job["title"] == "Guia Switch OLED"
    assert job["source_format"] == "pdf"
    assert job["chapter_count"] >= 2
    assert job["has_cover"] is True

    # Listar jobs
    jobs = client.get("/api/v1/admin/converter/jobs", headers=_auth()).json()["items"]
    assert any(j["id"] == job_id for j in jobs)

    # Preview capítulo 0
    prev0 = client.get(f"/api/v1/admin/converter/{job_id}/preview?chapter=0", headers=_auth())
    assert prev0.status_code == 200
    data0 = prev0.json()
    assert len(data0["chapters"]) >= 2
    assert "OLED" in data0["html"]
    assert "coração" in data0["html"] or "ação" in data0["html"]

    # Cover
    cov = client.get(f"/api/v1/admin/converter/{job_id}/cover", headers=_auth())
    assert cov.status_code == 200

    # Download EPUB válido
    dl = client.get(f"/api/v1/admin/converter/{job_id}/download", headers=_auth())
    assert dl.status_code == 200
    assert zipfile.is_zipfile(io.BytesIO(dl.content))
    with zipfile.ZipFile(io.BytesIO(dl.content)) as zf:
        assert "META-INF/container.xml" in zf.namelist()

    # Descartar conversão
    rm = client.delete(f"/api/v1/admin/converter/{job_id}", headers=_auth())
    assert rm.status_code == 200
    assert client.get(f"/api/v1/admin/converter/{job_id}/preview", headers=_auth()).status_code == 404


def test_converter_job_matches_downloaded_spine(client: TestClient, tmp_path: Path):
    response = client.post(
        "/api/v1/admin/converter/convert",
        headers=_auth(),
        files={"file": ("ensaio.pdf", make_book(), "application/pdf")},
        data={"include_cover": "false"},
    )
    assert response.status_code == 201, response.text
    job = response.json()
    assert job["chapter_count"] == 3
    assert any("Sumário impresso" in warning for warning in job["warnings"])
    route = f"/api/v1/admin/converter/{job['id']}"
    jobs = client.get("/api/v1/admin/converter/jobs", headers=_auth()).json()["items"]
    saved_job = next(item for item in jobs if item["id"] == job["id"])
    assert saved_job["warnings"] == job["warnings"]

    download = client.get(f"{route}/download", headers=_auth())
    assert download.status_code == 200
    epub_path = tmp_path / "download.epub"
    epub_path.write_bytes(download.content)
    meta = parse_epub_metadata(epub_path)
    assert meta.chapter_count == job["chapter_count"]
    for index, expected_text in enumerate(("A editora comenta", "Sou daqui.", "Adeus.")):
        response = client.get(f"{route}/preview", params={"chapter": index}, headers=_auth())
        assert response.status_code == 200
        preview = response.json()
        downloaded = get_epub_chapter_preview(epub_path, index)
        assert preview["chapters"] == meta.chapters
        assert preview["current_index"] == index
        assert preview["chapter_title"] == downloaded["chapter_title"]
        assert preview["html"] == downloaded["html"]
        assert preview["word_count"] == downloaded["word_count"]
        assert expected_text in preview["html"]
