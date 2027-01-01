from __future__ import annotations

import io
import posixpath
from pathlib import Path
from xml.etree import ElementTree as ET
from zipfile import ZIP_STORED, ZipFile

import pymupdf
import pytest
from bs4 import BeautifulSoup
from PIL import Image

from app.converter import ConversionOptions, convert_to_epub
from app.epub_meta import get_epub_chapter_preview, parse_epub_metadata
from app.pdf_layout import _split_initial


def add_page(doc):
    return doc.new_page(width=420, height=600)


def center(page, y, text, size=18):
    x = (page.rect.width - pymupdf.Font("helv").text_length(text, fontsize=size)) / 2
    page.insert_text((x, y), text, fontsize=size)


def make_book() -> bytes:
    with pymupdf.open() as doc:
        page = add_page(doc)
        center(page, 85, "Sumário")
        page.insert_text((55, 130), "Ensaio sobre a cidade .................................. 3", fontsize=11)
        page.insert_text((55, 150), "Capítulo IV ............................................. 16", fontsize=11)
        page.insert_text((55, 170), "Capítulo I", fontsize=11)
        page.insert_text((365, 170), "5", fontsize=11)
        page.insert_text((55, 190), "Capítulo I", fontsize=11)
        page.insert_text((365, 190), "7", fontsize=11)

        page = add_page(doc)
        center(page, 82, "O homem que não quis ser tecla")
        center(page, 104, "de piano")
        page.insert_text((55, 150), "A editora comenta a origem desta narrativa.", fontsize=11)

        page = add_page(doc)
        center(page, 75, "I", 23)
        center(page, 105, "A chegada", 19)
        page = add_page(doc)
        center(page, 85, "Capítulo I", 16)
        page.insert_text((55, 157), "S", fontsize=34)
        page.insert_text((77, 139), "ou daqui. Esta é a primeira visita.", fontsize=11)

        page = add_page(doc)
        center(page, 75, "II", 23)
        center(page, 105, "A partida", 19)
        page = add_page(doc)
        center(page, 85, "Capítulo I", 16)
        page.insert_text((55, 145), "Adeus.", fontsize=11)
        return doc.tobytes()


def convert(tmp_path: Path, pdf: bytes, **kwargs):
    source = tmp_path / "book.pdf"
    source.write_bytes(pdf)
    output = tmp_path / "book.epub"
    result = convert_to_epub(source, source.name, output, tmp_path / "cover.jpg", ConversionOptions(**kwargs))
    previews = [get_epub_chapter_preview(output, i) for i in range(result.chapter_count)]
    return result, output, previews


def preview_text(preview):
    soup = BeautifulSoup(preview["html"], "html.parser")
    return [" ".join(node.get_text().split()) for node in soup.select("h1, h2, p")]


def test_printed_contents_wrapped_headings_and_repeated_chapter_titles(tmp_path):
    result, output, previews = convert(tmp_path, make_book())
    assert result.chapter_count == 3
    assert any("Sumário impresso" in warning for warning in result.warnings)
    assert [p["chapter_title"] for p in previews] == [
        "O homem que não quis ser tecla de piano", "I A chegada — Capítulo I", "II A partida — Capítulo I",
    ]
    assert [preview_text(p) for p in previews] == [
        ["O homem que não quis ser tecla de piano", "A editora comenta a origem desta narrativa."],
        ["I A chegada", "Capítulo I", "Sou daqui. Esta é a primeira visita."],
        ["II A partida", "Capítulo I", "Adeus."],
    ]
    assert parse_epub_metadata(output).chapters == previews[0]["chapters"]


def test_epub_package_paths_and_hierarchy(tmp_path):
    result, output, _ = convert(tmp_path, make_book())
    with ZipFile(output) as archive:
        files = archive.namelist()
        assert archive.testzip() is None
        assert files[0] == "mimetype" and archive.getinfo("mimetype").compress_type == ZIP_STORED
        assert archive.read("mimetype") == b"application/epub+zip"
        container = ET.fromstring(archive.read("META-INF/container.xml"))
        opf_path = container.find(".//{*}rootfile").attrib["full-path"]
        base = posixpath.dirname(opf_path)
        opf = ET.fromstring(archive.read(opf_path))
        assert opf.attrib["version"] == "3.0"
        manifest = {node.attrib["id"]: node.attrib["href"] for node in opf.findall(".//{*}item")}
        nav_path = next(n.attrib["href"] for n in opf.findall(".//{*}item") if n.get("properties") == "nav")
        spine = opf.find("{*}spine")
        assert all(posixpath.join(base, href) in files for href in manifest.values())
        linear = [manifest[n.attrib["idref"]] for n in spine if
                  n.get("linear") != "no" and manifest[n.attrib["idref"]] != nav_path]
        assert len(set(linear)) == len(linear) == result.chapter_count
        documents = {path: ET.fromstring(archive.read(posixpath.join(base, path))) for path in linear}
        assert all(doc.find(".//{*}link").get("href") in manifest.values() for doc in documents.values())
        assert all(len(doc.findall(".//{*}h1")) == 1 for doc in documents.values())

        nav = ET.fromstring(archive.read(posixpath.join(base, nav_path)))
        nav_list = nav.find(".//{*}nav/{*}ol")
        assert [node.get("href") for node in nav_list.findall(".//{*}a")] == linear
        assert [node.text for node in nav_list.findall("./{*}li/{*}span")] == ["I A chegada", "II A partida"]
        ncx = ET.fromstring(archive.read(posixpath.join(base, manifest[spine.attrib["toc"]])))
        for point in ncx.findall(".//{*}navPoint"):
            src = point.find("{*}content").attrib["src"]
            path, _, anchor = src.partition("#")
            assert path in documents
            if anchor:
                assert documents[path].find(f".//*[@id='{anchor}']") is not None
        assert len(ncx.findall(".//{*}navPoint/{*}navPoint")) == 2


def test_outline_same_page_preserves_positions_and_ignores_invalid_titles(tmp_path):
    with pymupdf.open() as doc:
        page = add_page(doc)
        center(page, 75, "Primeira divisão", 18)
        center(page, 140, "Primeiro destino", 13)
        page.insert_text((55, 165), "Primeiro parágrafo.", fontsize=11)
        center(page, 260, "Segundo destino", 13)
        page.insert_text((55, 295), "Segundo parágrafo.", fontsize=11)
        doc.set_toc([[1, "Primeira divisão", 1, 70], [2, "Primeiro destino", 1, 134],
                     [2, "Segundo destino", 1, 254], [2, "Marcador sem título correspondente", 1, 410]])
        _, _, previews = convert(tmp_path, doc.tobytes())
    assert [p["chapter_title"] for p in previews] == [
        "Primeira divisão — Primeiro destino", "Primeira divisão — Segundo destino",
    ]
    assert [preview_text(p) for p in previews] == [
        ["Primeira divisão", "Primeiro destino", "Primeiro parágrafo."],
        ["Segundo destino", "Segundo parágrafo."],
    ]


def test_alternating_margins_and_options(tmp_path):
    with pymupdf.open() as doc:
        for i in range(4):
            page = add_page(doc)
            center(page, 28, ("Cabeçalho par", "Cabeçalho ímpar")[i % 2], 8)
            page.insert_text((55, 80), "Texto normal no começo da página.", fontsize=11)
            page.insert_text((55, 125), "42", fontsize=11)
            page.insert_text((55, 170), "O número interno acima faz parte do texto.", fontsize=11)
            center(page, 574, str(i + 1), 8)
        pdf = doc.tobytes()
    result, _, previews = convert(tmp_path, pdf)
    text = " ".join(sum((preview_text(p) for p in previews), []))
    assert result.chapter_count == 1
    assert "baixa confiança" in result.warnings[0]
    assert text.count("42") == 4
    assert "Cabeçalho" not in text
    result, _, previews = convert(tmp_path, pdf, detect_chapters=False, strip_headers_footers=False, include_cover=False)
    assert previews[0]["chapter_title"] == "Seção de leitura 1"
    assert "Cabeçalho par" in previews[0]["html"]
    assert "Cabeçalho ímpar" in previews[0]["html"]
    assert "<p>4</p>" in previews[0]["html"]
    assert not result.has_cover


def test_paragraph_crosses_pages_preserving_style_and_hyphens(tmp_path):
    with pymupdf.open() as doc:
        page = add_page(doc)
        lines = ["Com uma referência ao guarda-", "chuva de pano, ela explica a conver-"]
        page.insert_text((55, 536), lines[0], fontsize=11)
        page.insert_text((55, 550), lines[1], fontsize=11)
        page = add_page(doc)
        page.insert_text((55, 65), "são", fontsize=11)
        width = pymupdf.Font("helv").text_length("são ", fontsize=11)
        page.insert_text((55 + width, 65), "em silêncio.", fontsize=11, fontname="heit")
        page.insert_text((74, 80), "A conversão terminou: ação e coração.", fontsize=11)
        pdf = doc.tobytes()
    _, _, previews = convert(tmp_path, pdf)
    assert preview_text(previews[0]) == [
        "Com uma referência ao guarda-chuva de pano, ela explica a conversão em silêncio.",
        "A conversão terminou: ação e coração.",
    ]
    assert "<em>em silêncio.</em>" in previews[0]["html"]


def test_two_columns_and_footnote_stay_in_order(tmp_path):
    with pymupdf.open() as doc:
        page = add_page(doc)
        for x, labels in ((55, ("Esquerda primeira linha.", "Esquerda segunda linha.", "Esquerda terceira linha.")),
                          (235, ("Direita primeira linha.", "Direita segunda linha.", "Direita terceira linha."))):
            for i, label in enumerate(labels):
                # Alternate baselines across columns and use independent PDF text objects.
                page.insert_text((x, 115 + i * 30 + (x > 55) * 4), label, fontsize=11)
        page.insert_text((55, 537), "1. Nota de rodapé que deve ser mantida.", fontsize=8)
        _, _, previews = convert(tmp_path, doc.tobytes())
    assert preview_text(previews[0]) == [
        "Esquerda primeira linha.", "Esquerda segunda linha.", "Esquerda terceira linha.",
        "Direita primeira linha.", "Direita segunda linha.", "Direita terceira linha.",
        "1. Nota de rodapé que deve ser mantida.",
    ]


def test_three_columns_and_document_language(tmp_path):
    with pymupdf.open() as doc:
        page = add_page(doc)
        doc.xref_set_key(doc.pdf_catalog(), "Lang", "(en-US)")
        for i in range(3):
            for column, label in enumerate(("Left", "Middle", "Right")):
                page.insert_text((34 + column * 132, 100 + i * 32), f"{label} column row {i + 1}.", fontsize=10)
        _, output, previews = convert(tmp_path, doc.tobytes())
    assert parse_epub_metadata(output).language == "en-US"
    assert preview_text(previews[0]) == [
        f"{label} column row {i + 1}." for label in ("Left", "Middle", "Right") for i in range(3)
    ]


def test_image_initial_without_ocr_and_scanned_page_warn(tmp_path, monkeypatch):
    monkeypatch.setattr("app.pdf_structure.shutil.which", lambda _: None)
    raster = io.BytesIO()
    Image.new("RGB", (80, 80), "black").save(raster, format="PNG")
    with pymupdf.open() as doc:
        page = add_page(doc)
        center(page, 80, "Capítulo I")
        page.insert_image(pymupdf.Rect(55, 120, 90, 155), stream=raster.getvalue())
        page.insert_text((96, 133), "ou o narrador desta história.", fontsize=11)
        page = add_page(doc)
        page.insert_image(page.rect, stream=raster.getvalue(), keep_proportion=False)
        add_page(doc)  # Blank leaf is distinct from a scan.
        result, output, previews = convert(tmp_path, doc.tobytes())
    assert any("sem texto selecionável (2)" in warning for warning in result.warnings)
    assert any("Capitular" in warning and "páginas PDF 1." in warning for warning in result.warnings)
    assert preview_text(previews[0])[-1] == "ou o narrador desta história."
    with ZipFile(output) as archive:
        assert len([name for name in archive.namelist() if "/images/" in name]) == 1


@pytest.mark.parametrize(("marks", "expected"), [
    ([(5, 57, 35, 60)], "— "),
    ([(10, 21, 18, 32), (20, 21, 28, 32)], "“"),
    ([(6, 78, 11, 83), (16, 78, 21, 83), (26, 78, 31, 83)], "…"),
])
def test_initial_ocr_separates_leading_punctuation(marks, expected):
    crop = Image.new("L", (100, 100), 255)
    crop.paste(0, (40, 20, 82, 80))
    for box in marks:
        crop.paste(0, box)
    prefix, glyph = _split_initial(crop)
    assert prefix == expected
    assert glyph.size == (42, 60)
    assert glyph.getextrema() == (0, 0)


def test_tracking_and_sheared_verse_preserve_words_and_line_breaks(tmp_path):
    lines = ["A tarde cai", "ao longo do caminho", "e cada passo", "traz uma lembrança."]
    with pymupdf.open() as doc:
        page = add_page(doc)
        page.insert_text((55, 120), "2025", fontsize=10)
        page = add_page(doc)
        page.insert_text((55, 90), "O U T R A  V O Z", fontsize=10)
        for i, text in enumerate(lines):
            point = pymupdf.Point(55, 135 + 15 * i)
            page.insert_text(point, text, fontsize=11, morph=(point, pymupdf.Matrix(1, 0, .3, 1, 0, 0)))
        page.insert_text((55, 220), "O texto em prosa continua aqui.", fontsize=11)
        _, _, previews = convert(tmp_path, doc.tobytes())
    soup = BeautifulSoup(previews[0]["html"], "html.parser")
    assert [p.get_text() for p in soup.select("p")[:2]] == ["2025", "OUTRA VOZ"]
    assert [em.get_text() for em in soup.select("em")] == lines
    assert len(soup.select("br")) == len(lines) - 1


@pytest.mark.parametrize("suffix", ["mobi", "azw3"])
def test_legacy_mobi_html_writer(tmp_path, monkeypatch, suffix):
    extracted = tmp_path / "extract"
    extracted.mkdir()
    source_html = extracted / "book.html"
    source_html.write_text(
        '<html><head><title>Clássico</title><meta name="author" content="Autor"></head>'
        "<body><h1>Primeiro</h1><p>Um trecho <em>em itálico</em>.</p>"
        "<h2>Segundo</h2><p>Fecho.</p></body></html>", encoding="utf-8",
    )
    monkeypatch.setattr("app.converter.mobi.extract", lambda _: (str(extracted), str(source_html)))
    source = tmp_path / f"book.{suffix}"
    output = tmp_path / "book.epub"
    result = convert_to_epub(source, source.name, output, tmp_path / "cover.jpg", ConversionOptions())
    assert (result.title, result.author, result.source_format, result.chapter_count) == ("Clássico", "Autor", suffix, 2)
    assert "<em>em itálico</em>" in get_epub_chapter_preview(output, 0)["html"]


def test_azw3_passthrough_preserves_epub(tmp_path, monkeypatch):
    _, original, _ = convert(tmp_path, make_book())
    extracted = tmp_path / "extract"
    extracted.mkdir()
    source_epub = extracted / "book.epub"
    original_bytes = original.read_bytes()
    source_epub.write_bytes(original_bytes)
    monkeypatch.setattr("app.converter.mobi.extract", lambda _: (str(extracted), str(source_epub)))
    source = tmp_path / "book.azw3"
    output = tmp_path / "passthrough.epub"
    result = convert_to_epub(source, source.name, output, tmp_path / "cover.jpg", ConversionOptions())
    assert result.chapter_count == 3
    assert output.read_bytes() == original_bytes
