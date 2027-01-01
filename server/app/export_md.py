from __future__ import annotations

from collections import defaultdict
from typing import Iterable, Mapping

COLOR_NAMES = {
    0: "Amarelo",
    1: "Verde",
    2: "Azul",
    3: "Rosa",
}


def render_highlights_markdown(book_title: str, book_author: str, highlights: Iterable[Mapping]) -> str:
    by_chapter: dict[int, list[Mapping]] = defaultdict(list)
    for item in highlights:
        if item["deleted"]:
            continue
        by_chapter[int(item["chapter_idx"])].append(item)

    lines: list[str] = [
        f"# {book_title}",
        "",
        f"**Autor:** {book_author}",
        "",
    ]

    if not by_chapter:
        lines.append("_Nenhum grifo registrado para este livro._")
        lines.append("")
        return "\n".join(lines)

    for chapter_idx in sorted(by_chapter.keys()):
        lines.append(f"## Capítulo {chapter_idx + 1}")
        lines.append("")
        chapter_items = sorted(by_chapter[chapter_idx], key=lambda h: (int(h["start_char"]), int(h["end_char"])))
        for hl in chapter_items:
            color = COLOR_NAMES.get(int(hl["color_id"]), f"Cor {hl['color_id']}")
            quote = str(hl["quote_text"]).strip().replace("\r\n", "\n")
            quoted_lines = "\n".join(f"> {line}" if line else ">" for line in quote.split("\n"))
            lines.append(quoted_lines)
            lines.append("")
            meta = f"— *{color}*"
            if hl["created_at"]:
                meta += f" · `{hl['created_at']}`"
            lines.append(meta)
            note = (hl["note"] or "").strip()
            if note:
                lines.append("")
                lines.append(f"**Nota:** {note}")
            lines.append("")
            lines.append("---")
            lines.append("")

    return "\n".join(lines)
