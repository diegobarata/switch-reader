from __future__ import annotations

import html
import io
import os
import re
import shutil
import statistics
import uuid
from collections import Counter
from dataclasses import dataclass, field
from pathlib import Path

import mobi
import pymupdf
from bs4 import BeautifulSoup
from ebooklib import epub
from PIL import Image

MAX_COVER_SIZE = (240, 360)

CHAPTER_HEADING_RE = re.compile(
    r"^(cap[ií]tulo|chapter|parte|part|pr[oó]logo|prologue|ep[ií]logo|epilogue|introdu[cç][aã]o|ap[eê]ndice)\b",
    re.IGNORECASE,
)
PAGE_NUMBER_RE = re.compile(r"^\s*(?:p[aá]gina\s*)?\d{1,5}(?:\s*(?:/|de)\s*\d{1,5})?\s*$", re.IGNORECASE)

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
) -> int:
    book = epub.EpubBook()
    book.set_identifier(str(uuid.uuid4()))
    book.set_title(title)
    book.set_language(language or "pt")
    book.add_author(author or "Desconhecido")

    if cover_bytes:
        book.set_cover("cover.jpg", cover_bytes)

    style = epub.EpubItem(
        uid="style_default",
        file_name="styles/default.css",
        media_type="text/css",
        content=BASE_EPUB_CSS.encode("utf-8"),
    )
    book.add_item(style)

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

    book.toc = tuple(epub_chapters)
    book.add_item(epub.EpubNcx())
    book.add_item(epub.EpubNav())
    book.spine = ["nav"] + epub_chapters

    output_epub_path.parent.mkdir(parents=True, exist_ok=True)
    epub.write_epub(str(output_epub_path), book, {})
    return len(epub_chapters)


def _merge_lines_to_paragraph(lines: list[str]) -> str:
    merged = ""
    for raw in lines:
        line = " ".join(raw.split())
        if not line:
            continue
        if not merged:
            merged = line
        elif merged.endswith("-") and len(merged) >= 2 and merged[-2].isalpha() and line[0].islower():
            merged = merged[:-1] + line
        else:
            merged = f"{merged} {line}"
    return merged.strip()


def _detect_repeated_headers_footers(pages_lines: list[list[str]]) -> set[str]:
    if len(pages_lines) < 3:
        return set()
    counts: Counter[str] = Counter()
    for lines in pages_lines:
        non_empty = [l.strip() for l in lines if l.strip()]
        if not non_empty:
            continue
        edge_candidates = set(non_empty[:2] + non_empty[-2:])
        for cand in edge_candidates:
            if len(cand) <= 90:
                counts[cand] += 1
    threshold = max(3, int(len(pages_lines) * 0.5))
    return {text for text, freq in counts.items() if freq >= threshold}


def _convert_pdf(
    source_path: Path,
    original_filename: str,
    output_epub_path: Path,
    cover_out_path: Path,
    options: ConversionOptions,
) -> ConversionResult:
    warnings: list[str] = []
    doc = pymupdf.open(str(source_path))
    try:
        if len(doc) == 0:
            raise ValueError("O arquivo PDF está vazio (0 páginas).")

        # Extrai metadados
        meta = doc.metadata or {}
        title = (options.title or meta.get("title") or Path(original_filename).stem).strip()
        author = (options.author or meta.get("author") or "Desconhecido").strip()

        # Extrai texto estruturado de todas as páginas e calcula tamanho mediano de fonte
        page_blocks_all: list[list[dict]] = []
        raw_page_lines: list[list[str]] = []
        font_sizes: list[float] = []
        total_chars = 0

        for page in doc:
            page_dict = page.get_text("dict")
            page_blocks: list[dict] = []
            lines_flat: list[str] = []
            for block in page_dict.get("blocks", []):
                if block.get("type") != 0:
                    continue
                block_lines: list[str] = []
                block_sizes: list[float] = []
                block_bold = False
                for line in block.get("lines", []):
                    spans = line.get("spans", [])
                    line_text = "".join(s.get("text", "") for s in spans).strip()
                    if not line_text:
                        continue
                    block_lines.append(line_text)
                    lines_flat.append(line_text)
                    for span in spans:
                        stext = span.get("text", "").strip()
                        if not stext:
                            continue
                        size = float(span.get("size", 11.0))
                        font_sizes.append(size)
                        block_sizes.append(size)
                        flags = int(span.get("flags", 0))
                        if flags & 16:  # bold bit
                            block_bold = True
                if block_lines:
                    total_chars += sum(len(l) for l in block_lines)
                    page_blocks.append(
                        {
                            "lines": block_lines,
                            "avg_size": statistics.mean(block_sizes) if block_sizes else 11.0,
                            "bold": block_bold,
                        }
                    )
            page_blocks_all.append(page_blocks)
            raw_page_lines.append(lines_flat)

        if total_chars < 30:
            raise ValueError(
                "Este PDF parece ser escaneado (apenas imagens) e não contém camada de texto selecionável."
            )

        median_size = statistics.median(font_sizes) if font_sizes else 11.0
        repeated_edges = (
            _detect_repeated_headers_footers(raw_page_lines)
            if options.strip_headers_footers
            else set()
        )

        # Mapa de títulos do TOC embutido no PDF (1-indexed page)
        toc_by_page: dict[int, str] = {}
        if options.detect_chapters:
            try:
                for entry in doc.get_toc():
                    if len(entry) >= 3:
                        level, toc_title, page_num = entry[0], str(entry[1]).strip(), int(entry[2])
                        if level == 1 and toc_title and page_num not in toc_by_page:
                            toc_by_page[page_num] = toc_title
            except Exception:
                pass

        # Capa = página 1 renderizada
        cover_bytes: bytes | None = None
        if options.include_cover:
            try:
                pix = doc[0].get_pixmap(dpi=120, alpha=False)
                cover_bytes = _save_jpeg_bytes(pix.tobytes("jpeg"), cover_out_path)
            except Exception:
                warnings.append("Não foi possível gerar capa a partir da primeira página.")

        # Montagem dos capítulos
        chapters: list[tuple[str, list[str]]] = []
        current_title = title
        current_html_parts: list[str] = []

        def flush_chapter() -> None:
            if current_html_parts:
                chapters.append((current_title, current_html_parts.copy()))
                current_html_parts.clear()

        for p_idx, blocks in enumerate(page_blocks_all):
            page_num = p_idx + 1
            if options.detect_chapters and page_num in toc_by_page:
                flush_chapter()
                current_title = toc_by_page[page_num]
                current_html_parts.append(f"<h1>{html.escape(current_title)}</h1>")

            for block in blocks:
                filtered_lines = []
                for l in block["lines"]:
                    stripped = l.strip()
                    if options.strip_headers_footers:
                        if stripped in repeated_edges:
                            continue
                        if PAGE_NUMBER_RE.match(stripped) and len(stripped) <= 20:
                            continue
                    filtered_lines.append(stripped)

                text = _merge_lines_to_paragraph(filtered_lines)
                if not text:
                    continue

                is_heading = False
                if options.detect_chapters and len(text) <= 140:
                    if block["avg_size"] >= median_size * 1.25:
                        is_heading = True
                    elif CHAPTER_HEADING_RE.match(text) and (block["bold"] or len(text) <= 75):
                        is_heading = True

                if is_heading:
                    # Evita duplicar título logo após abrir capítulo pelo TOC
                    if current_html_parts and text.lower() == current_title.lower():
                        continue
                    flush_chapter()
                    current_title = text
                    current_html_parts.append(f"<h1>{html.escape(text)}</h1>")
                else:
                    current_html_parts.append(f"<p>{html.escape(text)}</p>")

        flush_chapter()

        if not chapters:
            raise ValueError("Nenhum conteúdo textual legível foi encontrado após o processamento do PDF.")

        # Se nenhum capítulo foi detectado e o documento é enorme, divide para manter fluidez no Switch
        if len(chapters) == 1 and len(chapters[0][1]) > 80:
            all_parts = chapters[0][1]
            chunk_size = 50
            chapters = [
                (f"Seção {i // chunk_size + 1}", all_parts[i : i + chunk_size])
                for i in range(0, len(all_parts), chunk_size)
            ]
            warnings.append("Nenhum marcador de capítulo explícito encontrado; texto dividido em seções equilibradas.")

        final_chapters = [(ct, "\n".join(parts)) for ct, parts in chapters]
        chapter_count = _write_epub_from_chapters(
            output_epub_path=output_epub_path,
            title=title,
            author=author,
            language="pt",
            chapters_data=final_chapters,
            cover_bytes=cover_bytes,
        )

        return ConversionResult(
            title=title,
            author=author,
            source_format="pdf",
            chapter_count=chapter_count,
            has_cover=cover_bytes is not None,
            warnings=warnings,
        )
    finally:
        doc.close()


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
