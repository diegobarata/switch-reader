"""Classify PDF reading structure before producing reflowable XHTML."""

from __future__ import annotations

import html
import re
import shutil
import unicodedata
from collections import Counter
from dataclasses import dataclass, field, replace

import pymupdf

from .pdf_layout import (
    Line, Page, classify_margins, dominant_size, extract_pages, image_bytes,
    join_lines, order_page, render_paragraph, restore_initials,
)

_PART = re.compile(r"^(?:parte|part|livro|book|seção|section)(?:\s+(?:[IVXLCDM]+|\d+))?(?:\s*[:.\-—].*)?$", re.I)
_CHAPTER = re.compile(r"^(?:cap[ií]tulo|chapter|chapitre|kapitel)\s+(?:[IVXLCDM]+|\d+)\b.*$", re.I)
_EDITORIAL = re.compile(r"^(?:introdu[çc][ãa]o|pref[áa]cio|posf[áa]cio|pr[óo]logo|ep[íi]logo|ap[êe]ndice|preface|introduction|afterword|appendix|prologue|epilogue|nota\b.*)$", re.I)
_ROMAN = re.compile(r"[IVXLCDM]{1,8}")
_DOTTED = re.compile(r"^(.+?)\s*(?:[.·…‥⋅] *){2,}(\d{1,5}|[IVXLCDM]{1,8})$", re.I)
_NUMBER = re.compile(r"\d{1,5}|[IVXLCDM]{1,8}")
_CONTENTS = {"sumario", "indice", "conteudo", "contents", "tableofcontents", "indicedelcontenido",
             "tabledesmatieres", "inhaltsverzeichnis", "sommario"}
_END_SENTENCE = re.compile(r"""[.!?…][)”’"']*$""")
_WORDS = re.compile(r"[^\W\d_]+(?:[-‑][^\W\d_]+)*")


def _key(text: str) -> str:
    return "".join(c for c in unicodedata.normalize("NFKD", text.casefold()) if c.isalnum())


def _untrack(text: str) -> str:
    if re.fullmatch(r"(?:[A-ZÀ-Ý] ){2,}[A-ZÀ-Ý]", text):
        return text.replace(" ", "")
    return text


@dataclass(frozen=True)
class ContentsEntry:
    lines: tuple[Line, ...]
    title: str
    printed_page: str
    destination: tuple[int, float] | None
    section_id: str | None = None


@dataclass
class Block:
    markup: str
    lines: tuple[Line, ...]
    content: bool = True


@dataclass
class Section:
    id: str
    title: str
    kind: str
    level: int
    parent_id: str | None
    heading: tuple[Line, ...] = ()
    blocks: list[Block] = field(default_factory=list)
    label: str = ""

    @property
    def has_content(self) -> bool:
        return any(block.content for block in self.blocks)

    @property
    def pages(self) -> set[int]:
        return {line.page for line in self.heading} | {line.page for block in self.blocks for line in block.lines}


@dataclass
class PdfBook:
    sections: list[Section]
    contents: list[ContentsEntry]
    images: dict[str, bytes]
    warnings: list[str]


def _contents(pages: list[Page], body_size: float) -> tuple[list[ContentsEntry], set[tuple[int, int, int]]]:
    entries = []
    omitted = set()
    continued = False
    for page in pages:
        lines = sorted((line for line in page.lines if line.spans and not line.margin),
                       key=lambda line: (line.baseline, line.box.x0))
        heading = next((line for line in lines[:5] if _key(line.text) in _CONTENTS), None)
        found = []
        used: set[tuple[int, int, int]] = set()
        for index, line in enumerate(lines):
            if line.sources[0] in used:
                continue
            text = line.text
            pair = (line,)
            dotted = _DOTTED.fullmatch(text)
            if dotted:
                name, number = dotted.groups()
            else:
                following = lines[index + 1] if index + 1 < len(lines) else None
                separated = re.fullmatch(r"(.{2,100}?)\s+(\d{1,5})", text)
                if (following and abs(line.baseline - following.baseline) < body_size * .35
                        and following.box.x0 - line.box.x1 > body_size * 1.3
                        and _NUMBER.fullmatch(following.text) and not _NUMBER.fullmatch(text)):
                    name, number = text.rstrip(" .·…"), following.text
                    pair = (line, following)
                elif separated and not (_CHAPTER.fullmatch(text) or _PART.fullmatch(text)):
                    name, number = separated.groups()
                else:
                    continue
            destination = next(((link["page"], link["to"].y) for link in page.links
                                if link.get("page", -1) >= 0 and isinstance(link.get("to"), pymupdf.Point)
                                and link["from"].intersects(line.box)), None)
            found.append((ContentsEntry(pair, name, number, destination), bool(dotted) or len(pair) == 2))
            used.update(source for item in pair for source in item.sources)

        strong = sum(aligned or entry.destination is not None for entry, aligned in found)
        chapter_refs = sum(bool(_CHAPTER.fullmatch(entry.title)) for entry, _ in found)
        density = len(used) / max(1, len(lines))
        contents_page = ((heading is not None and (strong or len(found) >= 2 and density >= .45))
                         or (strong >= 3 and density >= .55)
                         or (continued and strong >= 2 and density >= .45)
                         or (chapter_refs >= 3 and density >= .7))
        if not contents_page:
            for entry, _ in found:
                if len(entry.lines) == 1 and _DOTTED.fullmatch(entry.lines[0].text) and _CHAPTER.fullmatch(entry.title):
                    entries.append(entry)
                    omitted.update(entry.lines[0].sources)
            continued = False
            continue
        continued = True
        if heading:
            omitted.update(heading.sources)

        # Keep actual prose on mixed pages. Only omit reference rows, numbered
        # continuations, and short part labels within the printed contents region.
        last_reference = max(entry.lines[-1].baseline for entry, _ in found)
        first_reference = min(entry.lines[0].baseline for entry, _ in found)
        for entry, aligned in found:
            if aligned or entry.destination or (heading and len(entry.title) < 95) or chapter_refs >= 3:
                entries.append(entry)
                omitted.update(source for item in entry.lines for source in item.sources)
        for line in lines:
            in_region = (heading.baseline if heading else first_reference) <= line.baseline <= last_reference
            linked = any(link["from"].intersects(line.box) for link in page.links)
            if in_region and len(line.text) < 85 and (
                linked or _PART.fullmatch(_untrack(line.text)) or _ROMAN.fullmatch(line.text)
            ):
                omitted.update(line.sources)
        linked_titles = [entry.destination for entry, _ in found if entry.destination]
        if density > .72 and (heading or linked_titles):
            # Unnumbered, centered labels between groups of numbered references.
            for line in lines:
                if first_reference <= line.baseline <= last_reference and len(line.text) <= 60 and (
                    abs((line.box.x0 + line.box.x1) / 2 - page.width / 2) < page.width * .09
                ) and not _END_SENTENCE.search(line.text):
                    omitted.update(line.sources)
    return entries, omitted


@dataclass
class Heading:
    lines: tuple[Line, ...]
    title: str
    kind: str
    confident: bool
    kicker: Line | None = None


def _headings(page: Page, body: float, book_title: str, bookmarked: set[str]) -> list[Heading]:
    lines = [line for line in page.lines if line.spans and not line.margin]
    results = []

    def centered(line: Line) -> bool:
        left, right = page.bounds.get(line.column, (0, page.width))
        axis = line.box.x0 + line.box.x1
        return min(abs(axis - left - right), abs(axis - page.width)) <= page.width * .11

    def short(line: Line) -> bool:
        return (len(line.text) <= 150 and any(c.isalnum() for c in line.text)
                and not _END_SENTENCE.search(line.text) and not _DOTTED.fullmatch(line.text))

    def compatible(first: Line, second: Line) -> bool:
        close = .35 * body <= second.baseline - first.baseline <= max(first.size, second.size) * 1.65
        alignment = (centered(first) and centered(second)) or abs(first.box.x0 - second.box.x0) <= body * .5
        style = abs(first.size - second.size) <= max(first.size, second.size) * .17
        return close and alignment and style and first.column == second.column

    cursor = 0
    while cursor < len(lines):
        line = lines[cursor]
        title = _untrack(line.text)
        part = _PART.fullmatch(title)
        chapter = _CHAPTER.fullmatch(title)
        editorial = _EDITORIAL.fullmatch(title)
        roman = _ROMAN.fullmatch(title)
        previous = lines[cursor - 1] if cursor else None
        top_gap = not previous or previous.column != line.column or line.baseline - previous.baseline >= body * 1.65
        following = lines[cursor + 1:cursor + 3]
        bottom_gap = not following or following[0].baseline - line.baseline >= body * 1.65
        bold = any(span.flags & 16 for span in line.spans if span.text.strip())
        prominent = line.size >= body * 1.17 or bold
        if not short(line) or (len(title) == 1 and not roman):
            cursor += 1
            continue
        if page.number < 3 and prominent and centered(line):
            title_lines = [line]
            for candidate in [line, *following]:
                if candidate is not line:
                    if not centered(candidate) or candidate.box.y0 - title_lines[-1].box.y1 > body * 2:
                        break
                    title_lines.append(candidate)
                if _key(" ".join(item.text for item in title_lines)) == _key(book_title):
                    break
            if _key(" ".join(item.text for item in title_lines)) == _key(book_title):
                results.append(Heading(tuple(title_lines), book_title, "front", False))
                cursor += len(title_lines)
                continue

        group = [line]
        kicker = None
        kind = "part" if part or roman else "chapter" if chapter else "editorial" if editorial else "heading"
        confident = False
        if (part or roman) and (centered(line) or prominent) and top_gap:
            for other in following:
                other_title = _untrack(other.text)
                last = group[-1]
                if (not short(other) or not centered(other) or _CHAPTER.fullmatch(other_title)
                        or _key(other_title) in bookmarked
                        or other.column != line.column or other.box.y0 - last.box.y1 > body * 2.6
                        or other.baseline <= last.baseline or other.size < body * 1.05
                        or len(other_title) > 100):
                    break
                group.append(other)
            # An isolated roman numeral needs a title or strong typographic evidence.
            confident = bool(part or len(group) > 1 or (prominent and bottom_gap))
            title = " ".join(_untrack(item.text) for item in group)
            if part and len(group) > 1 and _ROMAN.fullmatch(group[1].text) and len(group) == 3:
                title = f"{_untrack(line.text).capitalize()} {group[1].text} — {group[2].text}"
        elif chapter and (top_gap or prominent) and (centered(line) or prominent or bottom_gap):
            confident = True
        elif editorial and top_gap and (centered(line) or prominent):
            confident = True
            if following and centered(following[0]) and short(following[0]) and (
                following[0].size >= body * 1.3
                and _key(following[0].text) not in bookmarked
                and 0 < following[0].baseline - line.baseline <= following[0].size * 1.8
            ):
                kicker = line
                group = [following[0]]
                title = following[0].text
        elif prominent and top_gap:
            # Size alone is weak evidence, especially on title pages and for furniture.
            confident = bool(following and (centered(line) or bottom_gap) and
                             (line.size >= body * 1.3 or bold and centered(line)))
        else:
            cursor += 1
            continue

        if kind != "part":
            end = cursor + len(group) + int(kicker is not None)
            while end < len(lines) and len(group) < 4:
                other = lines[end]
                if (not short(other) or not compatible(group[-1], other)
                        or _key(other.text) in bookmarked
                        or _PART.fullmatch(other.text) or _CHAPTER.fullmatch(other.text)
                        or _EDITORIAL.fullmatch(other.text) or _ROMAN.fullmatch(other.text)):
                    break
                group.append(other)
                title += " " + other.text
                end += 1

        if kind == "heading" and confident and centered(line) and not kicker:
            # A generic display title in the middle of prose needs separation below it
            # as well. Preserve weaker candidates as subheadings in the current section.
            following_index = cursor + len(group)
            if following_index >= len(lines) or lines[following_index].baseline - group[-1].baseline < body * 1.65:
                confident = False
        selected = tuple(([kicker] if kicker else []) + group)
        results.append(Heading(selected, title, kind, confident, kicker))
        cursor += len(selected)
    return results


@dataclass
class Bookmark:
    id: str
    title: str
    level: int
    parent_id: str | None
    page: int
    y: float | None


def _outline(doc: pymupdf.Document) -> list[Bookmark]:
    stack: list[Bookmark] = []
    marks = []
    for level, title, page_number, detail in doc.get_toc(simple=False):
        if not title.strip():
            continue
        while stack and stack[-1].level >= level:
            stack.pop()
        destination = detail.get("to")
        y = None if not isinstance(destination, pymupdf.Point) else destination.y
        mark = Bookmark(f"outline-{len(marks) + 1}", title.strip(), level, stack[-1].id if stack else None,
                        page_number - 1, y)
        marks.append(mark)
        stack.append(mark)
    return marks


def _match_outline(marks: list[Bookmark], pages: list[Page], headings: list[Heading]) -> dict[tuple, Bookmark]:
    matches = {}
    positions = {line.sources[0]: (page.number, index)
                 for page in pages for index, line in enumerate(page.lines)}
    last_position = (-1, -1)
    by_page: dict[int, list[Heading]] = {}
    for heading in headings:
        by_page.setdefault(heading.lines[0].page, []).append(heading)
    for mark in marks:
        if not 0 <= mark.page < len(pages):
            continue
        label = _key(mark.title)

        def matches_title(title: str) -> bool:
            return _key(title) == label

        candidates = [heading for heading in by_page.get(mark.page, []) if matches_title(heading.title)
                      or (heading.kicker and matches_title(heading.kicker.text + heading.title))]
        if not candidates:
            candidates = [
                Heading((line,), line.text, "chapter", True) for line in pages[mark.page].lines
                if not line.margin and matches_title(line.text)
                and (mark.y is None or abs(line.baseline - mark.y) < pages[mark.page].height * .23)
            ]
        if candidates:
            best = min(candidates, key=lambda h: abs(h.lines[0].baseline - (mark.y or 0)))
            source = best.lines[0].sources[0]
            if positions[source] > last_position:
                if source not in {h.lines[0].sources[0] for h in by_page.get(mark.page, [])}:
                    headings.append(best)
                    by_page.setdefault(mark.page, []).append(best)
                matches[source] = mark
                last_position = positions[source]
    return matches


def _mark_verse(page: Page, body: float) -> None:
    """Keep line breaks in runs of short italic lines with ragged right edges."""
    run: list[Line] = []

    def finish() -> None:
        if len(run) >= 4 and max(l.box.x1 for l in run) - min(l.box.x1 for l in run) > body * 2:
            for line in run:
                line.verse = True
        run.clear()

    for line in page.lines:
        italic = any(s.style & 2 for s in line.spans) and all(
            s.style & 2 for s in line.spans if s.text.strip()
        )
        if not italic or line.margin or line.box.width > page.width * .56:
            finish()
            continue
        if run and (line.column != run[-1].column or abs(line.size - run[-1].size) > .5
                    or not body * .7 < line.baseline - run[-1].baseline < body * 1.8):
            finish()
        run.append(line)
    finish()


def _continues(previous: Line, line: Line, pages: list[Page], body: float, left: float) -> bool:
    if previous.margin or line.margin or previous.tracked or line.tracked or previous.column != line.column:
        return False
    if previous.verse or line.verse:
        return previous.verse and line.verse and previous.page == line.page and (
            0 < line.baseline - previous.baseline < body * 1.8
        )
    if not previous.text or not line.text or abs(previous.size - line.size) > body * .18:
        return False
    if line.text.startswith(("—", "–", "•")):
        return False
    page = pages[line.page]
    baseline_delta = line.baseline - previous.baseline
    if line.page == previous.page and abs(baseline_delta) <= body * .23:
        return line.box.x0 >= previous.box.x1 - body * .2
    if line.page == previous.page and not 0 < baseline_delta <= max(previous.size, line.size) * 1.6:
        return False
    if line.page > previous.page + 1:
        return False

    origin, _ = page.bounds.get(line.column, (left, page.width))
    _, edge = pages[previous.page].bounds.get(previous.column, (left, page.width - left))
    same_block = previous.sources[-1][:2] == line.sources[0][:2]
    # A continuing drop-cap wrap or hanging indent keeps the same x.
    indented = line.box.x0 > origin + body * .85 and line.box.x0 > previous.box.x0 + body * .6
    terminal = bool(_END_SENTENCE.search(previous.text))
    if terminal and previous.box.x1 < edge - body * 2 and line.box.x0 > origin + body * .85:
        return False
    if indented and (terminal or not same_block or previous.box.x1 < edge - body * 2):
        return False
    if line.page != previous.page:
        return (not terminal or (previous.box.x1 >= edge - body and line.text[0].islower())
                ) and line.box.x0 <= origin + body * .85
    if terminal and previous.box.x1 < edge - body * 1.6 and not same_block:
        return False
    return True


def _write_heading(heading: Heading, tag: str, section_id: str = "") -> str:
    target = f' id="{section_id}"' if section_id else ""
    kicker = f"<p><strong>{html.escape(_untrack(heading.kicker.text))}</strong></p>" if heading.kicker else ""
    return f"{kicker}<{tag}{target}>{html.escape(heading.title)}</{tag}>"


def _compact(sections: list[Section]) -> list[Section]:
    required = set()
    for section in reversed(sections):
        if section.has_content or section.id in required:
            required.add(section.id)
            if section.parent_id:
                required.add(section.parent_id)
    retained = []
    pending = []
    for section in sections:
        if section.id in required:
            if section.has_content and pending:
                section.blocks[:0] = pending
                pending = []
            retained.append(section)
        else:
            pending.extend(replace(block, markup=block.markup.replace("<h1", "<h2").replace("</h1>", "</h2>"))
                           for block in section.blocks)
    if pending and retained:
        retained[-1].blocks.extend(pending)
    if not retained:
        sections[0].blocks = pending
        return sections[:1]
    return retained


def _label_sections(sections: list[Section]) -> None:
    by_id = {section.id: section for section in sections}
    labels = Counter()
    for section in sections:
        names = [section.title]
        parent_id = section.parent_id
        while parent_id and parent_id in by_id:
            parent = by_id[parent_id]
            names.append(parent.title)
            parent_id = parent.parent_id
        section.label = " — ".join(reversed(names))
        labels[section.label] += 1
    for section in sections:
        if section.has_content and labels[section.label] > 1:
            section.label += f" (p. {min(section.pages) + 1})"
    duplicates = Counter(section.label for section in sections if section.has_content)
    for index, section in enumerate((s for s in sections if s.has_content), 1):
        if duplicates[section.label] > 1:
            section.label += f" ({index})"


def _associate_contents(entries: list[ContentsEntry], sections: list[Section]) -> list[ContentsEntry]:
    result = []
    for entry in entries:
        token = _key(entry.title)
        matches = [s for s in sections if s.heading and (_key(s.title) == token or token.endswith(_key(s.title)))]
        if entry.destination:
            page, y = entry.destination
            matches = [s for s in matches if s.heading[0].page == page]
            matches.sort(key=lambda s: abs(s.heading[0].baseline - y))
        target = matches[0].id if len(matches) == 1 or matches and entry.destination else None
        result.append(ContentsEntry(entry.lines, entry.title, entry.printed_page, entry.destination, target))
    return result


def build_pdf_book(doc: pymupdf.Document, title: str, *, detect_chapters: bool,
                   strip_headers_footers: bool, include_cover: bool) -> PdfBook:
    pages = extract_pages(doc)
    if not any(line.spans for page in pages for line in page.lines):
        raise ValueError("Este PDF parece ser escaneado (apenas imagens) e não contém camada de texto selecionável.")
    size = dominant_size(pages)
    classify_margins(pages, size, strip_headers_footers)
    contents, omitted = _contents(pages, size)
    warnings = []
    contents_pages = {source[0] for source in omitted}
    if omitted:
        numbers = sorted(page + 1 for page in contents_pages)
        page_label = ", ".join(map(str, numbers))
        warnings.append(f"Sumário impresso identificado: {len(contents)} referências retiradas do fluxo "
                        f"de leitura (páginas PDF {page_label}).")

    missing_text, missing_initial, failed_images = [], [], set()
    images: dict[str, bytes] = {}
    tesseract = shutil.which("tesseract")
    scanned = set()
    cover_without_text = False
    for page in pages:
        source = doc[page.number]
        if not any(line.spans and not line.margin for line in page.lines):
            # Distinguish image-only pages from intentionally blank leaves.
            pixels = source.get_pixmap(matrix=pymupdf.Matrix(.25, .25), colorspace=pymupdf.csGRAY)
            if min(pixels.samples, default=255) < 215:
                if page.number == 0 and include_cover:
                    cover_without_text = True
                    page.lines = [line for line in page.lines if not line.image]
                else:
                    missing_text.append(page.number + 1)
                    if any(im["bbox"] and pymupdf.Rect(im["bbox"]).get_area() >= source.rect.get_area() * .7
                           for im in source.get_image_info()):
                        scanned.add(page.number)
        page.lines = [line for line in page.lines if all(s not in omitted for s in line.sources)]
        if page.number in contents_pages and not any(line.spans and not line.margin for line in page.lines):
            page.lines = [line for line in page.lines if not line.image]
        order_page(page, size)
        _mark_verse(page, size)
        if restore_initials(doc, page, size, tesseract):
            missing_initial.append(page.number + 1)

    try:
        marks = _outline(doc) if detect_chapters else []
    except (RuntimeError, ValueError):
        marks = []
        warnings.append("Não foi possível ler os marcadores do PDF.")
    bookmarked: dict[int, set[str]] = {}
    for mark in marks:
        bookmarked.setdefault(mark.page, set()).add(_key(mark.title))
    headings = [
        heading for page in pages for heading in _headings(page, size, title, bookmarked.get(page.number, set()))
    ] if detect_chapters else []
    for h in headings:
        if any(entry.destination and h.lines[0].page == entry.destination[0]
               and (_key(entry.title) == _key(h.title) or _key(entry.title).endswith(_key(h.title)))
               for entry in contents):
            h.confident = True
    matches = _match_outline(marks, pages, headings)
    mark_ids = {mark.id for mark in matches.values()}
    active_groups = {mark.parent_id for mark in marks if mark.id in mark_ids and mark.parent_id}
    for mark in reversed(marks):
        if mark.id in active_groups and mark.parent_id:
            active_groups.add(mark.parent_id)
    if any(mark.id not in mark_ids | active_groups for mark in marks):
        warnings.append("Alguns marcadores do PDF não tinham destino e título confirmados; foi usada a estrutura do texto.")

    starts = {h.lines[0].sources[0]: h for h in headings}
    used_headings = {s for h in headings for line in h.lines[1:] for s in line.sources}
    words = {m.group().casefold() for page in pages for line in page.lines for m in _WORDS.finditer(line.text)}
    current = Section("front", title, "front", 1, None)
    sections = [current]
    paragraphs: list[Line] = []
    current_part: Section | None = None
    found_section = False
    outline_sections: dict[str, Section] = {}
    mark_lookup = {mark.id: mark for mark in marks}
    lefts = sorted(bounds[0] for page in pages for column, bounds in page.bounds.items() if column == 0)
    left = lefts[len(lefts) // 2] if lefts else 0

    def flush() -> None:
        if paragraphs:
            if paragraphs[0].verse:
                text = "<br/>".join(render_paragraph([line], words) for line in paragraphs)
            else:
                text = render_paragraph(paragraphs, words)
            current.blocks.append(Block(f"<p>{text}</p>", tuple(paragraphs)))
            paragraphs.clear()

    def ensure_parent(mark_id: str | None) -> Section | None:
        if mark_id is None:
            return None
        if mark_id not in outline_sections:
            bookmark = mark_lookup[mark_id]
            parent = ensure_parent(bookmark.parent_id)
            group = Section(mark_id, bookmark.title, "part", bookmark.level, parent.id if parent else None)
            outline_sections[mark_id] = group
            sections.append(group)
        return outline_sections[mark_id]

    for page in pages:
        for line in page.lines:
            source = line.sources[0]
            if source in used_headings:
                continue
            if line.image:
                if page.number in scanned or line.box.height < size * .7:
                    continue
                # Keep original image resources. Scanned text pages require OCR,
                # and decorative trims do not interrupt a flowing paragraph.
                flush()
                try:
                    ext, data = image_bytes(line)
                except (OSError, ValueError, RuntimeError, TypeError):
                    failed_images.add(page.number + 1)
                    continue
                name = f"images/p{line.page + 1:04d}-{source[1]}.{ext}"
                images[name] = data
                current.blocks.append(Block(f'<p><img src="{name}" alt="Ilustração do PDF"/></p>', (line,), False))
                continue
            if not line.text:
                continue
            heading = starts.get(source)
            mark = matches.get(source)
            if heading:
                flush()
                if heading.confident or mark:
                    found_section = True
                    kind = "part" if mark and mark.id in active_groups else heading.kind
                    if kind == "editorial":
                        current_part = None
                    parent = ensure_parent(mark.parent_id) if mark else (None if kind == "part" else current_part)
                    section_id = mark.id if mark else f"p{page.number + 1:04d}-{source[1]}-{source[2]}"
                    current = Section(section_id, heading.title, kind,
                                      parent.level + 1 if parent else 1, parent.id if parent else None, heading.lines)
                    sections.append(current)
                    if mark:
                        outline_sections[mark.id] = current
                    if kind == "part":
                        current_part = current
                    current.blocks.append(Block(_write_heading(heading, "h1", current.id), heading.lines, False))
                else:
                    current.blocks.append(Block(_write_heading(heading, "h2"), heading.lines, False))
                continue
            if paragraphs and not _continues(paragraphs[-1], line, pages, size, left):
                flush()
            paragraphs.append(line)
    flush()

    if cover_without_text:
        warnings.append("A página PDF 1 foi usada como capa e não contém texto selecionável.")
    if missing_text:
        warnings.append("Extração incompleta: páginas PDF sem texto selecionável "
                        f"({', '.join(map(str, missing_text))}). OCR de página inteira não foi aplicado.")
    if missing_initial:
        warnings.append("Capitular em imagem não recuperada com confiança nas páginas PDF "
                        f"{', '.join(map(str, missing_initial))}.")
    if failed_images:
        warnings.append(f"Imagens não extraídas nas páginas PDF {', '.join(map(str, sorted(failed_images)))}.")
    if images:
        warnings.append("Ilustrações incorporadas ao EPUB. A prévia web e a leitura nativa exibem o texto dessas seções.")

    sections = _compact(sections)
    if not any(s.has_content for s in sections):
        if not any(s.blocks for s in sections):
            raise ValueError("Nenhum conteúdo textual legível foi encontrado após o processamento do PDF.")
        # A short document can consist entirely of headings.
        sections[0].blocks = [Block(block.markup, block.lines) for section in sections for block in section.blocks]
    if not found_section or not detect_chapters:
        if detect_chapters:
            warnings.append("Estrutura de capítulos com baixa confiança; usadas seções de leitura.")
        blocks = [block for section in sections for block in section.blocks]
        sections = [Section(f"reading-{i // 50 + 1}", f"Seção de leitura {i // 50 + 1}", "reading",
                            1, None, blocks=blocks[i:i + 50])
                    for i in range(0, len(blocks), 50)]

    _label_sections(sections)
    return PdfBook(sections, _associate_contents(contents, sections), images, warnings)
