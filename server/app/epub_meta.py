from __future__ import annotations

import hashlib
import io
import posixpath
import re
import zipfile
from dataclasses import dataclass, field
from pathlib import Path
from urllib.parse import unquote
from xml.etree import ElementTree as ET

from bs4 import BeautifulSoup
from PIL import Image

MAX_COVER_SIZE = (240, 360)


@dataclass
class EpubMetadata:
    title: str
    author: str
    language: str
    description: str
    chapter_count: int
    sha256: str
    has_cover: bool
    chapters: list[dict] = field(default_factory=list)


def compute_sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            digest.update(chunk)
    return digest.hexdigest()


def _local_name(tag: str) -> str:
    if "}" in tag:
        return tag.split("}", 1)[1]
    return tag


def _resolve_zip_path(base_dir: str, href: str) -> str:
    clean = unquote(href.split("#", 1)[0]).replace("\\", "/").strip()
    if not clean:
        return ""
    if clean.startswith("/"):
        return posixpath.normpath(clean.lstrip("/"))
    joined = posixpath.join(base_dir, clean) if base_dir else clean
    return posixpath.normpath(joined).lstrip("/")


def _find_opf_path(zf: zipfile.ZipFile) -> str:
    names = set(zf.namelist())
    if "META-INF/container.xml" in names:
        try:
            raw = zf.read("META-INF/container.xml")
            root = ET.fromstring(raw)
            for elem in root.iter():
                if _local_name(elem.tag) == "rootfile":
                    full_path = elem.attrib.get("full-path", "").strip()
                    if full_path and full_path in names:
                        return full_path
        except ET.ParseError:
            pass

    for name in sorted(names):
        if name.lower().endswith(".opf"):
            return name

    raise ValueError("Arquivo EPUB inválido: não foi encontrado META-INF/container.xml ou arquivo .opf.")


def _save_cover_jpg(raw_bytes: bytes, cover_out_path: Path) -> bool:
    try:
        with Image.open(io.BytesIO(raw_bytes)) as img:
            if img.mode in ("RGBA", "LA", "P"):
                background = Image.new("RGB", img.size, (18, 18, 22))
                converted = img.convert("RGBA")
                background.paste(converted, mask=converted.split()[-1])
                img = background
            elif img.mode != "RGB":
                img = img.convert("RGB")
            img.thumbnail(MAX_COVER_SIZE, Image.Resampling.LANCZOS)
            cover_out_path.parent.mkdir(parents=True, exist_ok=True)
            img.save(cover_out_path, format="JPEG", quality=85, optimize=True)
        return True
    except Exception:
        return False


def _extract_toc_titles(
    zf: zipfile.ZipFile,
    opf_dir: str,
    manifest: dict[str, dict[str, str]],
    spine_ids: list[str],
    names_set: set[str],
) -> dict[str, str]:
    titles: dict[str, str] = {}

    # 1) EPUB 3 nav document
    for item in manifest.values():
        props = item.get("properties", "").split()
        if "nav" in props:
            nav_path = _resolve_zip_path(opf_dir, item.get("href", ""))
            if nav_path in names_set:
                try:
                    soup = BeautifulSoup(zf.read(nav_path), "html.parser")
                    nav_dir = posixpath.dirname(nav_path)
                    for a in soup.select("nav a[href]"):
                        href = a.get("href", "")
                        resolved = _resolve_zip_path(nav_dir, href)
                        label = " ".join(a.get_text(" ", strip=True).split())
                        if resolved and label and resolved not in titles:
                            titles[resolved] = label
                except Exception:
                    pass

    # 2) EPUB 2 NCX fallback
    if not titles:
        for item in manifest.values():
            if item.get("media_type") == "application/x-dtbncx+xml" or item.get("href", "").lower().endswith(".ncx"):
                ncx_path = _resolve_zip_path(opf_dir, item.get("href", ""))
                if ncx_path in names_set:
                    try:
                        ncx_dir = posixpath.dirname(ncx_path)
                        root = ET.fromstring(zf.read(ncx_path))
                        for nav_point in root.iter():
                            if _local_name(nav_point.tag) != "navPoint":
                                continue
                            label_text = ""
                            src = ""
                            for child in nav_point.iter():
                                lname = _local_name(child.tag)
                                if lname == "text" and child.text and not label_text:
                                    label_text = " ".join(child.text.split())
                                elif lname == "content" and child.attrib.get("src") and not src:
                                    src = child.attrib["src"]
                            if src and label_text:
                                resolved = _resolve_zip_path(ncx_dir, src)
                                if resolved and resolved not in titles:
                                    titles[resolved] = label_text
                    except Exception:
                        pass

    return titles


def _read_opf_structure(zf: zipfile.ZipFile) -> tuple[str, dict[str, str], dict[str, dict[str, str]], list[str], str]:
    opf_path = _find_opf_path(zf)
    opf_dir = posixpath.dirname(opf_path)
    root = ET.fromstring(zf.read(opf_path))

    meta: dict[str, str] = {
        "title": "",
        "author": "",
        "language": "pt-BR",
        "description": "",
    }
    cover_meta_id = ""
    manifest: dict[str, dict[str, str]] = {}
    spine_ids: list[str] = []

    for elem in root.iter():
        lname = _local_name(elem.tag)
        if lname == "title" and elem.text and not meta["title"]:
            meta["title"] = elem.text.strip()
        elif lname == "creator" and elem.text and not meta["author"]:
            meta["author"] = elem.text.strip()
        elif lname == "language" and elem.text:
            meta["language"] = elem.text.strip()
        elif lname == "description" and elem.text and not meta["description"]:
            meta["description"] = elem.text.strip()
        elif lname == "meta" and elem.attrib.get("name", "").lower() == "cover":
            cover_meta_id = elem.attrib.get("content", "").strip()
        elif lname == "item":
            item_id = elem.attrib.get("id", "").strip()
            if item_id:
                manifest[item_id] = {
                    "id": item_id,
                    "href": elem.attrib.get("href", "").strip(),
                    "media_type": elem.attrib.get("media-type", "").strip(),
                    "properties": elem.attrib.get("properties", "").strip(),
                }
        elif lname == "itemref":
            idref = elem.attrib.get("idref", "").strip()
            linear = elem.attrib.get("linear", "yes").strip().lower()
            if idref and linear != "no":
                spine_ids.append(idref)

    return opf_dir, meta, manifest, spine_ids, cover_meta_id


def _find_cover_bytes(
    zf: zipfile.ZipFile,
    opf_dir: str,
    manifest: dict[str, dict[str, str]],
    cover_meta_id: str,
) -> bytes | None:
    names_set = set(zf.namelist())
    candidates: list[str] = []

    # EPUB 3 cover-image property
    for item in manifest.values():
        if "cover-image" in item.get("properties", "").split():
            candidates.append(_resolve_zip_path(opf_dir, item.get("href", "")))

    # EPUB 2 <meta name="cover" content="...">
    if cover_meta_id and cover_meta_id in manifest:
        candidates.append(_resolve_zip_path(opf_dir, manifest[cover_meta_id].get("href", "")))

    # Heuristic by id/href
    for item in manifest.values():
        mtype = item.get("media_type", "")
        if not mtype.startswith("image/"):
            continue
        blob = (item.get("id", "") + " " + item.get("href", "")).lower()
        if "cover" in blob or "capa" in blob:
            candidates.append(_resolve_zip_path(opf_dir, item.get("href", "")))

    for path in candidates:
        if path and path in names_set:
            try:
                return zf.read(path)
            except KeyError:
                continue
    return None


def _heading_from_html(raw: bytes) -> str:
    try:
        soup = BeautifulSoup(raw, "html.parser")
        for tag_name in ("h1", "h2", "h3"):
            node = soup.find(tag_name)
            if node:
                txt = " ".join(node.get_text(" ", strip=True).split())
                if txt:
                    return txt[:120]
    except Exception:
        pass
    return ""


def _build_spine_chapter_list(
    zf: zipfile.ZipFile,
    opf_dir: str,
    manifest: dict[str, dict[str, str]],
    spine_ids: list[str],
) -> list[dict]:
    names_set = set(zf.namelist())
    toc_titles = _extract_toc_titles(zf, opf_dir, manifest, spine_ids, names_set)

    chapters: list[dict] = []
    for item_id in spine_ids:
        item = manifest.get(item_id)
        if not item:
            continue
        if "nav" in item.get("properties", "").split():
            continue
        mtype = item.get("media_type", "").lower()
        href = item.get("href", "")
        if mtype and mtype not in ("application/xhtml+xml", "text/html") and not href.lower().endswith(
            (".xhtml", ".html", ".htm")
        ):
            continue
        resolved = _resolve_zip_path(opf_dir, href)
        if not resolved or resolved not in names_set:
            continue
        title = toc_titles.get(resolved, "")
        if not title:
            title = _heading_from_html(zf.read(resolved))
        if not title:
            title = f"Capítulo {len(chapters) + 1}"
        chapters.append({"index": len(chapters), "title": title, "path": resolved})

    return chapters


def parse_epub_metadata(epub_path: Path, cover_out_path: Path | None = None, fallback_title: str = "") -> EpubMetadata:
    if not zipfile.is_zipfile(epub_path):
        raise ValueError("O arquivo enviado não é um EPUB válido (ZIP corrompido ou formato incorreto).")

    sha256 = compute_sha256(epub_path)

    try:
        with zipfile.ZipFile(epub_path, "r") as zf:
            opf_dir, meta, manifest, spine_ids, cover_meta_id = _read_opf_structure(zf)
            chapters = _build_spine_chapter_list(zf, opf_dir, manifest, spine_ids)

            has_cover = False
            if cover_out_path is not None:
                cover_bytes = _find_cover_bytes(zf, opf_dir, manifest, cover_meta_id)
                if cover_bytes:
                    has_cover = _save_cover_jpg(cover_bytes, cover_out_path)
    except ValueError:
        raise
    except Exception as exc:
        raise ValueError(f"Não foi possível ler o arquivo EPUB: {exc}") from exc

    title = meta["title"] or fallback_title or epub_path.stem
    author = meta["author"] or "Desconhecido"
    language = meta["language"] or "pt-BR"
    description = re.sub(r"<[^>]+>", " ", meta["description"]).strip()
    description = " ".join(description.split())

    return EpubMetadata(
        title=title,
        author=author,
        language=language,
        description=description,
        chapter_count=len(chapters),
        sha256=sha256,
        has_cover=has_cover,
        chapters=[{"index": c["index"], "title": c["title"]} for c in chapters],
    )


def _sanitize_html_fragment(raw_bytes: bytes) -> tuple[str, str]:
    text = raw_bytes.decode("utf-8", errors="replace")
    soup = BeautifulSoup(text, "html.parser")

    for forbidden in soup(["script", "style", "iframe", "object", "embed", "link", "meta", "noscript", "svg"]):
        forbidden.decompose()

    body = soup.body or soup
    allowed_tags = {
        "p", "h1", "h2", "h3", "h4", "h5", "h6",
        "blockquote", "ul", "ol", "li", "br", "hr",
        "em", "strong", "b", "i", "u", "s", "sub", "sup",
        "span", "div", "section", "article", "pre", "code", "a",
    }

    for tag in list(body.find_all(True)):
        if tag.name not in allowed_tags:
            tag.unwrap()
            continue
        clean_attrs: dict[str, str] = {}
        if tag.name == "a":
            href = str(tag.get("href", "")).strip()
            if href.startswith(("http://", "https://", "#")):
                clean_attrs["href"] = href
        tag.attrs = clean_attrs

    inner_html = body.decode_contents() if body.name == "body" else str(body)
    plain_text = " ".join(body.get_text(" ", strip=True).split())
    return inner_html, plain_text


def get_epub_chapter_preview(epub_path: Path, chapter_idx: int = 0) -> dict:
    with zipfile.ZipFile(epub_path, "r") as zf:
        opf_dir, meta, manifest, spine_ids, _ = _read_opf_structure(zf)
        chapters = _build_spine_chapter_list(zf, opf_dir, manifest, spine_ids)
        if not chapters:
            return {
                "title": meta["title"] or epub_path.stem,
                "author": meta["author"] or "Desconhecido",
                "chapters": [],
                "current_index": 0,
                "chapter_title": "",
                "html": "<p><em>Este EPUB não possui capítulos legíveis.</em></p>",
                "word_count": 0,
            }

        clamped_idx = max(0, min(chapter_idx, len(chapters) - 1))
        chosen = chapters[clamped_idx]
        html, plain_text = _sanitize_html_fragment(zf.read(chosen["path"]))
        return {
            "title": meta["title"] or epub_path.stem,
            "author": meta["author"] or "Desconhecido",
            "chapters": [{"index": c["index"], "title": c["title"]} for c in chapters],
            "current_index": clamped_idx,
            "chapter_title": chosen["title"],
            "html": html,
            "word_count": len(plain_text.split()),
        }
