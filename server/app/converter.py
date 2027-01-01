from __future__ import annotations

import html
import io
import os
import re
import shutil
import uuid
from collections import defaultdict
from dataclasses import dataclass, field
from pathlib import Path
from xml.etree import ElementTree as ET

import mobi
import pymupdf
from bs4 import BeautifulSoup
from ebooklib import epub
from PIL import Image

from .pdf_structure import PdfBook, Section, build_pdf_book

MAX_COVER_SIZE = (240, 360)

BASE_EPUB_CSS = """
body {
    font-family: serif;
    line-height: 1.55;
    margin: 0;
    padding: 0;
}
h1, h2, h3 {
    line-height: 1.25;
    margin: 1.2em 0 0.6em 0;
}
p {
    margin: 0 0 0.85em 0;
    text-align: left;
}
blockquote {
    margin: 1em 1.2em;
    font-style: italic;
}
img {
    max-width: 100%;
    height: auto;
}
"""


@dataclass
class ConversionOptions:
    title: str | None = None
    author: str | None = None
    detect_chapters: bool = True
    strip_headers_footers: bool = True
    include_cover: bool = True


@dataclass
class ConversionResult:
    title: str
    author: str
    source_format: str
    chapter_count: int
    has_cover: bool
    warnings: list[str] = field(default_factory=list)


def _save_jpeg_bytes(raw_bytes: bytes, cover_out_path: Path) -> bytes | None:
    try:
        with Image.open(io.BytesIO(raw_bytes)) as img:
            if img.mode in ("RGBA", "LA", "P"):
                bg = Image.new("RGB", img.size, (18, 18, 22))
                conv = img.convert("RGBA")
                bg.paste(conv, mask=conv.split()[-1])
                img = bg
            elif img.mode != "RGB":
                img = img.convert("RGB")
            img.thumbnail(MAX_COVER_SIZE, Image.Resampling.LANCZOS)
            buf = io.BytesIO()
            img.save(buf, format="JPEG", quality=85, optimize=True)
            data = buf.getvalue()
        cover_out_path.parent.mkdir(parents=True, exist_ok=True)
        cover_out_path.write_bytes(data)
        return data
    except Exception:
        return None


def _write_epub_from_chapters(
    output_epub_path: Path,
    title: str,
    author: str,
    language: str,
    chapters_data: list[tuple[str, str]],
    cover_bytes: bytes | None = None,
    *,
    pdf_book: PdfBook | None = None,
) -> int:
    book = epub.EpubBook()
    book.set_identifier(str(uuid.uuid4()))
    book.set_title(title)
    book.set_language(language or "pt")
    book.add_author(author or "Desconhecido")

    if cover_bytes:
        book.set_cover("cover.jpg", cover_bytes, create_page=pdf_book is None)

    style = epub.EpubItem(
        uid="style_default",
        file_name="styles/default.css",
        media_type="text/css",
        content=BASE_EPUB_CSS.encode("utf-8"),
    )
    book.add_item(style)

    if pdf_book is not None:
        for name, data in pdf_book.images.items():
            mime = "image/png" if name.endswith(".png") else "image/jpeg"
            book.add_item(epub.EpubItem(file_name=name, media_type=mime, content=data))
        chapters_data = _pdf_chapter_bodies(pdf_book)

    epub_chapters: list[epub.EpubHtml] = []
    for idx, (chap_title, chap_body_html) in enumerate(chapters_data):
        safe_title = (chap_title or f"Capítulo {idx + 1}").strip()
        item = epub.EpubHtml(
            title=safe_title,
            file_name=f"chap_{idx + 1:03d}.xhtml",
            lang=language or "pt",
        )
        item.content = (
            f"<html><head><title>{html.escape(safe_title)}</title></head>"
            f"<body>{chap_body_html}</body></html>"
        ).encode("utf-8")
        item.add_item(style)
        book.add_item(item)
        epub_chapters.append(item)

    if pdf_book is not None:
        _add_pdf_navigation(book, pdf_book, epub_chapters)
    else:
        book.toc = tuple(epub_chapters)
        book.add_item(epub.EpubNcx())
    book.add_item(epub.EpubNav())
    book.spine = ["nav"] + epub_chapters

    output_epub_path.parent.mkdir(parents=True, exist_ok=True)
    epub.write_epub(str(output_epub_path), book, {"raise_exceptions": True})
    return len(epub_chapters)


def _pdf_chapter_bodies(pdf_book: PdfBook) -> list[tuple[str, str]]:
    groups: dict[str, Section] = {}
    chapters = []
    for section in pdf_book.sections:
        if not section.has_content:
            groups[section.id] = section
            continue
        prefix = []
        parent_id = section.parent_id
        while parent_id in groups:
            group = groups.pop(parent_id)
            markup = "\n".join(block.markup for block in group.blocks)
            prefix.append(markup.replace("<h1", "<h2").replace("</h1>", "</h2>") or f'<div id="{group.id}"></div>')
            parent_id = group.parent_id
        body = "\n".join([*reversed(prefix), *(block.markup for block in section.blocks)])
        chapters.append((section.label, body))
    return chapters


def _add_pdf_navigation(book: epub.EpubBook, pdf_book: PdfBook, items: list[epub.EpubHtml]) -> None:
    document_items = dict(zip((s.id for s in pdf_book.sections if s.has_content), items, strict=True))
    children: dict[str | None, list[Section]] = defaultdict(list)
    for section in pdf_book.sections:
        children[section.parent_id].append(section)

    # The EPUB 3 navigation uses text labels for logical groups so the current
    # readers only associate actionable chapter links with each XHTML path.
    def nav(parent_id: str | None) -> tuple:
        result = []
        for section in children[parent_id]:
            item = document_items.get(section.id) or epub.Section(section.title)
            descendants = nav(section.id)
            result.append((item, descendants) if descendants else item)
        return tuple(result)

    book.toc = nav(None)
    ncx = ET.Element("ncx", xmlns="http://www.daisy.org/z3986/2005/ncx/", version="2005-1")
    head = ET.SubElement(ncx, "head")
    for name, value in (("uid", book.uid), ("depth", str(max(s.level for s in pdf_book.sections))),
                        ("totalPageCount", "0"), ("maxPageNumber", "0")):
        ET.SubElement(head, "meta", name=f"dtb:{name}", content=value)
    ET.SubElement(ET.SubElement(ncx, "docTitle"), "text").text = book.title
    nav_map = ET.SubElement(ncx, "navMap")

    def first_document(section: Section) -> epub.EpubHtml:
        while section.id not in document_items:
            section = children[section.id][0]
        return document_items[section.id]

    def ncx_nav(node: ET.Element, parent_id: str | None) -> None:
        for section in children[parent_id]:
            point = ET.SubElement(node, "navPoint", id=f"toc-{section.id}")
            ET.SubElement(ET.SubElement(point, "navLabel"), "text").text = (
                section.label if section.has_content else section.title
            )
            target = first_document(section).file_name
            if not section.has_content:
                target += f"#{section.id}"
            ET.SubElement(point, "content", src=target)
            ncx_nav(point, section.id)

    ncx_nav(nav_map, None)
    book.add_item(epub.EpubItem(uid="ncx", file_name="toc.ncx", media_type="application/x-dtbncx+xml",
                               content=ET.tostring(ncx, encoding="utf-8", xml_declaration=True)))


def _convert_pdf(
    source_path: Path,
    original_filename: str,
    output_epub_path: Path,
    cover_out_path: Path,
    options: ConversionOptions,
) -> ConversionResult:
    with pymupdf.open(str(source_path)) as doc:
        if not len(doc):
            raise ValueError("O arquivo PDF está vazio (0 páginas).")

        meta = doc.metadata or {}
        title = (options.title or meta.get("title") or Path(original_filename).stem).strip()
        author = (options.author or meta.get("author") or "Desconhecido").strip()
        lang_type, lang_hint = doc.xref_get_key(doc.pdf_catalog(), "Lang")
        language = lang_hint if lang_type == "string" and re.fullmatch(
            r"[A-Za-z]{2,8}(?:-[A-Za-z0-9]{1,8})*", lang_hint
        ) else "pt"
        pdf_book = build_pdf_book(
            doc, title, detect_chapters=options.detect_chapters,
            strip_headers_footers=options.strip_headers_footers, include_cover=options.include_cover,
        )

        cover_bytes = None
        if options.include_cover:
            try:
                pix = doc[0].get_pixmap(dpi=120, alpha=False)
                cover_bytes = _save_jpeg_bytes(pix.tobytes("jpeg"), cover_out_path)
            except (RuntimeError, ValueError):
                pass
            if cover_bytes is None:
                pdf_book.warnings.append("Não foi possível gerar capa a partir da primeira página.")

        chapter_count = _write_epub_from_chapters(
            output_epub_path, title, author, language, [], cover_bytes, pdf_book=pdf_book,
        )
        return ConversionResult(title, author, "pdf", chapter_count, cover_bytes is not None, pdf_book.warnings)


def _split_html_into_chapters(raw_html: str, default_title: str, detect_chapters: bool) -> tuple[list[tuple[str, str]], str, str]:
    soup = BeautifulSoup(raw_html, "html.parser")
    meta_title = ""
    meta_author = ""
    if soup.title and soup.title.string:
        meta_title = soup.title.string.strip()
    author_meta = soup.find("meta", attrs={"name": re.compile("^author$", re.I)})
    if author_meta and author_meta.get("content"):
        meta_author = str(author_meta["content"]).strip()

    for tag in soup(["script", "style", "iframe", "object", "embed", "link", "meta"]):
        tag.decompose()

    body = soup.body or soup
    chapters: list[tuple[str, list[str]]] = []
    current_title = meta_title or default_title
    current_parts: list[str] = []

    def flush() -> None:
        if current_parts:
            chapters.append((current_title, current_parts.copy()))
            current_parts.clear()

    children = [c for c in body.children if getattr(c, "name", None) or str(c).strip()]
    for node in children:
        name = getattr(node, "name", None)
        if name is None:
            txt = " ".join(str(node).split())
            if txt:
                current_parts.append(f"<p>{html.escape(txt)}</p>")
            continue

        if detect_chapters and name in ("h1", "h2"):
            heading_text = " ".join(node.get_text(" ", strip=True).split())
            if heading_text:
                flush()
                current_title = heading_text[:120]
                current_parts.append(f"<{name}>{html.escape(heading_text)}</{name}>")
                continue

        if name in ("p", "h1", "h2", "h3", "h4", "blockquote", "ul", "ol", "pre", "hr", "div", "section"):
            # Limpa atributos potencialmente inseguros
            for inner in node.find_all(True):
                inner.attrs = {}
            node.attrs = {}
            current_parts.append(str(node))
        else:
            txt = " ".join(node.get_text(" ", strip=True).split())
            if txt:
                current_parts.append(f"<p>{html.escape(txt)}</p>")

    flush()
    if not chapters:
        txt = " ".join(body.get_text(" ", strip=True).split())
        chapters = [(default_title, [f"<p>{html.escape(txt)}</p>"])]

    return [(t, "\n".join(parts)) for t, parts in chapters], meta_title, meta_author


def _convert_mobi(
    source_path: Path,
    original_filename: str,
    output_epub_path: Path,
    cover_out_path: Path,
    options: ConversionOptions,
) -> ConversionResult:
    warnings: list[str] = []
    tempdir: str | None = None
    source_ext = Path(original_filename).suffix.lower().lstrip(".") or "mobi"
    default_title = (options.title or Path(original_filename).stem).strip()

    try:
        tempdir, extracted_path = mobi.extract(str(source_path))
        extracted = Path(extracted_path)

        # Caso KF8/AZW3 que já extrai um EPUB pronto
        if extracted.suffix.lower() == ".epub" and extracted.exists():
            shutil.copyfile(extracted, output_epub_path)
            from .epub_meta import parse_epub_metadata

            epub_meta = parse_epub_metadata(output_epub_path, cover_out_path=cover_out_path if options.include_cover else None, fallback_title=default_title)
            return ConversionResult(
                title=options.title or epub_meta.title,
                author=options.author or epub_meta.author,
                source_format=source_ext,
                chapter_count=epub_meta.chapter_count,
                has_cover=epub_meta.has_cover,
                warnings=warnings,
            )

        # Caso clássico MOBI -> HTML extraído
        raw_html = extracted.read_text(encoding="utf-8", errors="replace")
        chapters_data, meta_title, meta_author = _split_html_into_chapters(
            raw_html,
            default_title=default_title,
            detect_chapters=options.detect_chapters,
        )

        # Tenta localizar imagem de capa extraída
        cover_bytes: bytes | None = None
        if options.include_cover and tempdir:
            for root_dir, _, files in os.walk(tempdir):
                for fname in sorted(files):
                    low = fname.lower()
                    if low.endswith((".jpg", ".jpeg", ".png")) and ("cover" in low or "00001" in low or "image000" in low):
                        img_path = Path(root_dir) / fname
                        cover_bytes = _save_jpeg_bytes(img_path.read_bytes(), cover_out_path)
                        if cover_bytes:
                            break
                if cover_bytes:
                    break

        final_title = (options.title or meta_title or default_title).strip()
        final_author = (options.author or meta_author or "Desconhecido").strip()
        chapter_count = _write_epub_from_chapters(
            output_epub_path=output_epub_path,
            title=final_title,
            author=final_author,
            language="pt",
            chapters_data=chapters_data,
            cover_bytes=cover_bytes,
        )
        return ConversionResult(
            title=final_title,
            author=final_author,
            source_format=source_ext,
            chapter_count=chapter_count,
            has_cover=cover_bytes is not None,
            warnings=warnings,
        )
    except Exception as mobi_exc:
        warnings.append(f"Extração MOBI direta falhou ({mobi_exc}); usado fallback via PyMuPDF.")
        doc = pymupdf.open(str(source_path))
        try:
            meta = doc.metadata or {}
            final_title = (options.title or meta.get("title") or default_title).strip()
            final_author = (options.author or meta.get("author") or "Desconhecido").strip()
            chapters: list[tuple[str, str]] = []
            for idx, page in enumerate(doc):
                text = page.get_text("text").strip()
                if not text:
                    continue
                paragraphs = [f"<p>{html.escape(' '.join(p.split()))}</p>" for p in re.split(r"\n{2,}", text) if p.strip()]
                if paragraphs:
                    chapters.append((f"Seção {idx + 1}", "\n".join(paragraphs)))
            if not chapters:
                raise ValueError(f"Não foi possível extrair texto deste arquivo {source_ext.upper()}: {mobi_exc}")
            chapter_count = _write_epub_from_chapters(
                output_epub_path=output_epub_path,
                title=final_title,
                author=final_author,
                language="pt",
                chapters_data=chapters,
                cover_bytes=None,
            )
            return ConversionResult(
                title=final_title,
                author=final_author,
                source_format=source_ext,
                chapter_count=chapter_count,
                has_cover=False,
                warnings=warnings,
            )
        finally:
            doc.close()
    finally:
        if tempdir and Path(tempdir).exists():
            shutil.rmtree(tempdir, ignore_errors=True)


def convert_to_epub(
    source_path: Path,
    original_filename: str,
    output_epub_path: Path,
    cover_out_path: Path,
    options: ConversionOptions,
) -> ConversionResult:
    ext = Path(original_filename).suffix.lower()
    if ext == ".pdf":
        return _convert_pdf(source_path, original_filename, output_epub_path, cover_out_path, options)
    if ext in (".mobi", ".azw3"):
        return _convert_mobi(source_path, original_filename, output_epub_path, cover_out_path, options)
    raise ValueError(f"Formato não suportado para conversão: '{ext}'. Use .pdf, .mobi ou .azw3.")
