"""Geometric extraction and reflow primitives for the PDF converter."""

from __future__ import annotations

import csv
import html
import io
import re
import subprocess
from bisect import bisect_right
from collections import Counter
from dataclasses import dataclass, field, replace
from statistics import median

import pymupdf
from PIL import Image, ImageOps


@dataclass(frozen=True)
class Span:
    text: str
    box: pymupdf.Rect
    baseline: float
    size: float
    font: str
    flags: int

    @property
    def style(self) -> int:
        return self.flags & (2 | 16)  # PyMuPDF italic and bold bits


def _span_gap(previous: Span, span: Span) -> bool:
    return span.box.x0 - previous.box.x1 > min(previous.size, span.size) * .2


@dataclass
class Line:
    page: int
    sources: tuple[tuple[int, int, int], ...]
    box: pymupdf.Rect
    spans: list[Span]
    column: int = 0
    margin: bool = False
    image: dict | None = None
    tracked: bool = False
    verse: bool = False

    @property
    def text(self) -> str:
        parts = []
        previous = None
        for span in self.spans:
            if previous and _span_gap(previous, span):
                parts.append(" ")
            parts.append(span.text)
            previous = span
        return " ".join("".join(parts).split())

    @property
    def size(self) -> float:
        sizes = sorted((span.size, len(span.text.strip())) for span in self.spans if span.text.strip())
        remaining = sum(count for _, count in sizes) / 2
        for size, count in sizes:
            remaining -= count
            if remaining <= 0:
                return size
        return 0

    @property
    def baseline(self) -> float:
        return self.spans[-1].baseline if self.spans else self.box.y1


@dataclass
class Page:
    number: int
    width: float
    height: float
    lines: list[Line]
    links: list[dict] = field(default_factory=list)
    bounds: dict[int, tuple[float, float]] = field(default_factory=dict)


def _extract_span(raw: dict, horizontal: bool) -> Span:
    box = pymupdf.Rect(raw["bbox"])
    x, baseline = raw["origin"]
    flags = raw["flags"]
    # A synthetic italic uses a sheared text matrix even with a regular font.
    # The lower left of its horizontal bounding box extends behind the origin.
    descent = box.y1 - baseline
    if horizontal and descent > raw["size"] * .1 and .15 <= (x - box.x0) / descent <= .45:
        flags |= pymupdf.TEXT_FONT_ITALIC
    return Span(raw["text"], box, baseline, raw["size"], raw["font"], flags)


def _normalize_tracking(line: Line) -> None:
    # Some exports insert one space between capitals and two between words.
    visible = [s for s in line.spans if s.text.strip()]
    if len(visible) != 1:
        return
    span = visible[0]
    text = span.text.strip()
    if text.isupper() and re.fullmatch(r"(?:[^\W\d_] +){3,}[^\W\d_]", text):
        words = [word.replace(" ", "") for word in re.split(" {2,}", text)]
        line.spans = [replace(span, text=" ".join(words))]
        line.tracked = True


def extract_pages(doc: pymupdf.Document) -> list[Page]:
    pages = []
    for page in doc:
        data = page.get_text("dict")
        lines = []
        for block_index, block in enumerate(data["blocks"]):
            if block["type"] == 1:
                # Keep placed raster assets with their reading position.
                lines.append(Line(page.number, ((page.number, block_index, 0),),
                                  pymupdf.Rect(block["bbox"]), [], image=block))
                continue
            for line_index, line in enumerate(block.get("lines", [])):
                horizontal = line["dir"][0] > .999
                spans = [_extract_span(s, horizontal) for s in line["spans"] if s["text"]]
                if spans and any(s.text.strip() for s in spans):
                    extracted = Line(page.number, ((page.number, block_index, line_index),),
                                     pymupdf.Rect(line["bbox"]), spans)
                    _normalize_tracking(extracted)
                    lines.append(extracted)
        pages.append(Page(page.number, data["width"], data["height"], lines, [
            link for link in page.get_links() if link["kind"] == pymupdf.LINK_GOTO
        ]))
    return pages


def dominant_size(pages: list[Page]) -> float:
    weighted: Counter[float] = Counter()
    for page in pages:
        for line in page.lines:
            if len(line.text) < 24 or not page.height * .08 < line.baseline < page.height * .91:
                continue
            for span in line.spans:
                weighted[round(span.size * 2) / 2] += sum(c.isalpha() for c in span.text)
    if weighted:
        return weighted.most_common(1)[0][0]
    sizes = [line.size for page in pages for line in page.lines if len(line.text) >= 4]
    return median(sizes) if sizes else 11.0


_PAGE_NUMBER = re.compile(r"(?:p[aá]g(?:ina)?\.?\s*)?\d{1,5}(?:\s*(?:/|de)\s*\d{1,5})?", re.I)
_ROMAN_PAGE = re.compile(r"[IVXLCDM]{1,8}")


def classify_margins(pages: list[Page], body_size: float, strip: bool) -> None:
    seen: dict[tuple, set[int]] = {}
    styles: dict[tuple, set[int]] = {}
    candidates = []
    for page in pages:
        ordered = sorted((line for line in page.lines if line.spans), key=lambda line: line.baseline)
        for index, line in enumerate(ordered):
            y = line.baseline / page.height
            if len(line.text) > 90 or line.size > body_size * 1.08 or .095 < y < .905:
                continue
            top = y <= .095
            if top and index != 0 or not top and index != len(ordered) - 1:
                continue
            neighbour_index = index + (1 if top else -1)
            if 0 <= neighbour_index < len(ordered):
                gap = abs(line.baseline - ordered[neighbour_index].baseline)
                if gap < body_size * 1.65:
                    continue
            span = line.spans[0]
            signature = (line.text.casefold(), top, round(y / .025), span.font, round(line.size))
            seen.setdefault(signature, set()).add(page.number)
            styles.setdefault(signature[1:], set()).add(page.number)
            candidates.append((page, line, signature, top))
    for page, line, signature, top in candidates:
        occurrences = len(seen[signature])
        # Distinguish recurrent marginal typography from repeated text inside the body.
        recurrent = occurrences >= 2 and (line.size < body_size * .98 or occurrences >= 3)
        running_style = top and line.size < body_size * .78 and len(styles[signature[1:]]) >= 3
        pagination = not top and (
            _PAGE_NUMBER.fullmatch(line.text) or (line.size < body_size * .95 and _ROMAN_PAGE.fullmatch(line.text)
                                                  and len(styles[signature[1:]]) >= 2)
        )
        if pagination or recurrent or running_style:
            line.margin = True
            if strip:
                page.lines.remove(line)


def _column_break(lines: list[Line], left_edge: float, right_edge: float, size: float) -> float | None:
    width = right_edge - left_edge
    body = [line for line in lines if not line.margin and len(line.text) >= 12
            and .8 * size <= line.size <= 1.16 * size
            and width * .15 <= line.box.width < width * .56]
    if len(body) < 4:
        return None
    best_score, best_x = 0, None
    for percent in range(27, 74, 2):
        x = left_edge + width * percent / 100
        left = [line for line in body if line.box.x1 <= x]
        right = [line for line in body if line.box.x0 >= x]
        if min(len(left), len(right)) < 2 or len(body) - len(left) - len(right) > max(1, len(body) // 5):
            continue
        overlap = min(max(l.box.y1 for l in left), max(l.box.y1 for l in right)) - max(
            min(l.box.y0 for l in left), min(l.box.y0 for l in right))
        start, end = max(l.box.x1 for l in left), min(l.box.x0 for l in right)
        gutter = end - start
        score = min(len(left), len(right)) * gutter
        if overlap > size and gutter >= size * .85 and score > best_score:
            best_score, best_x = score, (start + end) / 2
    return best_x


def _column_breaks(lines: list[Line], left: float, right: float, size: float) -> list[float]:
    split = _column_break(lines, left, right, size)
    if split is None:
        return []
    return [
        *_column_breaks([line for line in lines if line.box.x1 <= split], left, split, size),
        split,
        *_column_breaks([line for line in lines if line.box.x0 >= split], split, right, size),
    ]


def order_page(page: Page, size: float) -> None:
    def position(line):
        return line.box.y0 if line.image else line.baseline, line.box.x0

    breaks = _column_breaks(page.lines, 0, page.width, size)
    if not breaks:
        page.lines.sort(key=position)
    else:
        # Full-width lines delimit column runs, e.g. a heading above two columns.
        ordered = []
        columns: list[list[Line]] = [[] for _ in range(len(breaks) + 1)]
        body_end = max((line.baseline for line in page.lines if not line.margin and line.size >= size * .85),
                       default=0)
        for line in sorted(page.lines, key=position):
            column = bisect_right(breaks, line.box.x0)
            notes = line.spans and line.size < size * .85 and line.baseline > max(body_end, page.height * .78)
            if (column < len(breaks) and line.box.x1 > breaks[column]) or line.margin or notes:
                for run in columns:
                    ordered.extend(run)
                    run.clear()
                ordered.append(line)
                line.column = -1
            else:
                line.column = column
                columns[column].append(line)
        page.lines = ordered + [line for run in columns for line in run]

    by_column: dict[int, list[Line]] = {}
    for line in page.lines:
        if not line.margin and line.spans and .85 * size <= line.size <= 1.15 * size and len(line.text) >= 12:
            by_column.setdefault(line.column, []).append(line)
    for column, lines in by_column.items():
        starts = sorted(line.box.x0 for line in lines)
        ends = sorted(line.box.x1 for line in lines)
        page.bounds[column] = (starts[len(starts) // 5], ends[len(ends) * 4 // 5])


def join_lines(first: Line, second: Line, *, space: bool) -> Line:
    spans = first.spans + second.spans
    if space and not first.spans[-1].text[-1:].isspace() and not second.spans[0].text[:1].isspace():
        spans[len(first.spans) - 1] = replace(first.spans[-1], text=first.spans[-1].text + " ")
    return replace(first, sources=first.sources + second.sources, box=first.box | second.box, spans=spans)


def _split_initial(crop: Image.Image) -> tuple[str, Image.Image]:
    """Separate a small leading punctuation mark from a large decorative glyph."""
    ink = crop.point(lambda value: 255 if value < 128 else 0)
    columns = bytes(ink.getprojection()[0])
    runs = list(re.finditer(b"\x01+", columns))
    if len(runs) not in (2, 3, 4):
        return "", crop
    start = runs[-1].start()
    letter = ink.crop((start, 0, crop.width, crop.height)).getbbox()
    prefix = ink.crop((0, 0, start, crop.height)).getbbox()
    if not letter or not prefix:
        return "", crop
    x0, y0, x1, y1 = prefix
    height = letter[3] - letter[1]
    width = x1 - x0
    if height < crop.height * .35 or y1 - y0 > height * .32:
        return "", crop
    if width > 5 * (y1 - y0) and letter[1] < y0 < letter[3]:
        mark = "— "
    elif len(runs) == 4 and y0 >= letter[3] - height * .15 and width < height * .8:
        mark = "…"
    elif abs(y0 - letter[1]) < height * .15 and 1.2 < width / (y1 - y0) < 2.5:
        mark = "“"
    else:
        return "", crop
    return mark, crop.crop((start, letter[1], start + letter[2], letter[3]))


def _recognize_initial(doc: pymupdf.Document, image: Line, tesseract: str | None) -> str | None:
    if not tesseract:
        return None
    try:
        # Only the candidate glyph is rendered and sent to the local executable.
        pixels = doc[image.page].get_pixmap(matrix=pymupdf.Matrix(6, 6), clip=image.box,
                                            colorspace=pymupdf.csGRAY, alpha=False)
        glyph = Image.frombytes("L", (pixels.width, pixels.height), pixels.samples)
        # Keep the crop shallow: letters with a descender may extend near the frame.
        x, y = round(glyph.width * .08), round(glyph.height * .08)
        crop = glyph.crop((x, y, glyph.width - x, glyph.height - y))
        histogram = crop.histogram()
        if sum(histogram[:128]) > sum(histogram[128:]):
            crop = ImageOps.invert(crop)
        prefix, crop = _split_initial(crop)
        # Accept only readings that agree across two binarizations.
        guesses = []
        for variant, threshold in ((ImageOps.autocontrast(crop, cutoff=1), 128), (crop, 100)):
            data = io.BytesIO()
            binary = variant.point(lambda value: 0 if value < threshold else 255)
            ImageOps.expand(binary, border=18, fill=255).save(data, format="PNG")
            result = subprocess.run([tesseract, "stdin", "stdout", "--psm", "10", "tsv"],
                                    input=data.getvalue(), capture_output=True, timeout=3, check=True)
            words = [row for row in csv.DictReader(io.StringIO(result.stdout.decode()), delimiter="\t")
                     if row.get("level") == "5" and row.get("text", "").strip()]
            if len(words) == 1:
                guesses.append((words[0]["text"].strip(), float(words[0]["conf"])))
        if len(guesses) == 2:
            (char, first), (other, second) = guesses
            letter = char.lstrip("“‘\"'—–…")
            if char == other and len(letter) == 1 and letter.isupper() and min(first, second) >= 75:
                return prefix + char
    except (OSError, subprocess.SubprocessError, RuntimeError, ValueError):
        pass
    return None


def restore_initials(doc: pymupdf.Document, page: Page, size: float, tesseract: str | None) -> bool:
    missing = False
    for initial in list(page.lines):
        char = initial.text
        is_text = len(char) == 1 and char.isalpha() and initial.size >= size * 1.6
        is_image = initial.image is not None and size * 1.5 <= initial.box.height <= size * 5 and (
            size * .8 <= initial.box.width <= size * 5)
        if not (is_text or is_image):
            continue
        neighbours = [
            line for line in page.lines if line is not initial and line.text and not line.margin
            and line.column == initial.column and .75 * size <= line.size <= size * 1.25
            and -size * .25 <= line.box.x0 - initial.box.x1 <= size
            and initial.box.y0 - size * .3 <= line.baseline <= initial.box.y1 + size * .3
        ]
        if not neighbours:
            continue
        body = min(neighbours, key=lambda line: line.baseline)
        start = body.text.lstrip("“‘\"'«([{—– ")
        if not start or not (start[0].islower() or (is_text and start.startswith(char))):
            continue
        if is_image:
            char = _recognize_initial(doc, initial, tesseract)
            if not char:
                missing = True
                continue
            initial.spans = [replace(body.spans[0], text=char)]
        # A duplicate text layer sometimes already contains the initial on the same baseline.
        elif start.startswith(char):
            if initial.box.x1 < body.spans[0].box.x0:
                continue
            initial.spans = [replace(initial.spans[0], text="")]
        if initial.spans[-1].box.x1 < body.box.x0:
            initial.spans[-1] = replace(initial.spans[-1],
                                        box=initial.spans[-1].box | body.spans[0].box)
        joined = join_lines(initial, body, space=False)
        page.lines[page.lines.index(body)] = replace(joined, image=None)
        page.lines.remove(initial)
    return missing


def image_bytes(line: Line) -> tuple[str, bytes]:
    image = line.image
    if image["ext"] in ("png", "jpeg", "jpg") and not image.get("mask"):
        return ("png" if image["ext"] == "png" else "jpg"), image["image"]
    with Image.open(io.BytesIO(image["image"])) as source:
        result = source.convert("RGBA")
        if image.get("mask"):
            with Image.open(io.BytesIO(image["mask"])) as mask:
                result.putalpha(mask.convert("L"))
        output = io.BytesIO()
        result.save(output, format="PNG")
        return "png", output.getvalue()


_WORD_AT_END = re.compile(r"([^\W\d_]+)[-\u00ad]$")
_WORD_AT_START = re.compile(r"^([^\W\d_]+)")


def render_paragraph(lines: list[Line], words: set[str]) -> str:
    chars: list[tuple[str, int]] = []
    for line in lines:
        spans = line.spans
        if chars:
            tail = "".join(c for c, _ in chars[-80:])
            preceding = _WORD_AT_END.search(tail)
            following = _WORD_AT_START.match(line.text)
            if preceding and following:
                joined = (preceding[1] + following[1]).casefold()
                hyphenated = (preceding[1] + "-" + following[1]).casefold()
                # An uncertain visible hyphen is retained. Soft hyphens are discretionary.
                if tail.endswith("\u00ad") or (joined in words and hyphenated not in words):
                    chars.pop()
            else:
                chars.append((" ", 0))
        previous = None
        for span in spans:
            if previous and span.text and chars and not chars[-1][0].isspace() and (
                not span.text[0].isspace() and _span_gap(previous, span)
            ):
                chars.append((" ", 0))
            chars.extend((char, span.style) for char in span.text if char in "\t\n\r" or ord(char) >= 32)
            previous = span
        while chars and chars[-1][0].isspace():
            chars.pop()
    # Style whole tokens so the native parser cannot insert spaces inside a word
    # when a PDF changes font mid-token (including decorated drop capitals).
    runs: list[tuple[int, list[str]]] = []
    token: list[tuple[str, int]] = []

    def emit() -> None:
        if token:
            style = Counter(style for _, style in token).most_common(1)[0][0]
            if not runs or runs[-1][0] != style:
                runs.append((style, []))
            if any(parts for _, parts in runs):
                runs[-1][1].append(" ")
            runs[-1][1].append("".join(char for char, _ in token).replace("\u00ad", ""))
            token.clear()

    for char, style in chars:
        if char.isspace():
            emit()
        else:
            token.append((char, style))
    emit()

    rendered = []
    for style, parts in runs:
        value = "".join(parts)
        # Keep token separators outside inline nodes for preview word counts.
        prefix = " " if value.startswith(" ") else ""
        value = html.escape(value.lstrip())
        if style & 2:
            value = f"<em>{value}</em>"
        if style & 16:
            value = f"<strong>{value}</strong>"
        rendered.append(prefix + value)
    return "".join(rendered)
