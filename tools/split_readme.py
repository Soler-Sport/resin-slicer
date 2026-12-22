#!/usr/bin/env python3
"""One-off: splits README.md into README.md (what the program is, download, build, what is missing, licences) and
topic files in docs/. Every "## " section (and the "### Олежка" part of the Lychee one) goes to exactly one place,
word for word; an unknown heading stops the script, so nothing is dropped. Run from the root of the repository:

    python3 tools/split_readme.py && git rm -q tools/split_readme.py

Links inside a moved section are made relative to docs/ (docs/x.md -> x.md, other relative paths -> ../)."""
import re
import sys
from pathlib import Path

KEEP = "README.md"
# file: (title, line for the list in README)
DOCS = {
    "docs/usage.md": ("Работа в программе",
                      "загрузка, выбор и гизмо, копии, раскладка, столы, ремонт, полость, отверстия, разрез, булевы "
                      "операции, нарезка и отправка, вид, измерения, текст"),
    "docs/supports.md": ("Поддержки", "авто-поддержки, ручная расстановка и правка, распорки, подложка, «Олежка»"),
    "docs/printing.md": ("Печать: засветка и калибровка", "компенсация засветки, матрица экспозиций"),
    "docs/printers.md": ("Принтеры", "тип проектора, отступы области печати, принтеры из CHITUBOX"),
    "docs/projects.md": ("Проекты CHITUBOX и Lychee", "открытие `.chitubox` и `.lys`, экспорт в Lychee"),
    "docs/hardware.md": ("Форматы и проверка на железе", "как сверены Goo и CTB, что проверено печатью, а что нет"),
    "docs/interface.md": ("Язык и темы", "переводы интерфейса и свои темы оформления"),
    "docs/development.md": ("Для разработчика", "цели сборки, тесты, `rs_cli`, скорость и замеры"),
}
PLACE = {
    "## Скачать": KEEP,
    "## Сборка": KEEP,
    "## Что внутри": "docs/development.md",
    "## Как проверено": "docs/hardware.md",
    "## Что проверено на железе, а что нет": "docs/hardware.md",
    "## Чего ещё нет": KEEP,
    "## Проекты, ремонт, полость, отверстия": "docs/usage.md",
    "## Скорость": "docs/development.md",
    "## Подготовка: загрузка, гизмо, горячие клавиши": "docs/usage.md",
    "## Поддержки": "docs/supports.md",
    "## Язык интерфейса": "docs/interface.md",
    "## Темы оформления": "docs/interface.md",
    "## Вид: изометрия, шейдер, наложение": "docs/usage.md",
    "## Тип проектора и отступы области печати": "docs/printers.md",
    "## Принтеры из CHITUBOX": "docs/printers.md",
    "## Компенсация засветки": "docs/printing.md",
    "## Калибровка: матрица экспозиций": "docs/printing.md",
    "## Измерения": "docs/usage.md",
    "## Текст": "docs/usage.md",
    "## Проекты CHITUBOX": "docs/projects.md",
    "## Проекты Lychee": "docs/projects.md",
    "### Олежка": "docs/supports.md",
    "## Лицензии и происхождение": KEEP,
}
# the order of the topic files inside each docs file follows README; usage.md starts with Подготовка
FIRST = {"docs/usage.md": "## Подготовка: загрузка, гизмо, горячие клавиши"}


def place_of(heading):
    for key, dest in PLACE.items():
        if heading == key or heading.startswith(key + ":") or heading.startswith(key + " "):
            return key, dest
    return None, None


def relink(text):
    def fix(m):
        url = m.group(2)
        if re.match(r"[a-z]+:", url) or url.startswith("#") or url.startswith("/"):
            return m.group(0)
        url = url[len("docs/"):] if url.startswith("docs/") else "../" + url
        return f"{m.group(1)}({url})"
    return re.sub(r"(\]\s?)\(([^)\s]+)\)", fix, text)


def main():
    src = Path(KEEP).read_text(encoding="utf-8")
    lines = src.splitlines(keepends=True)
    head, sections, cur = [], [], None
    in_code = False
    for line in lines:
        if line.startswith("```"):
            in_code = not in_code
        is_heading = not in_code and (line.startswith("## ") or line.startswith("### Олежка"))
        if is_heading:
            key, dest = place_of(line.rstrip("\n"))
            if dest is None:
                sys.exit(f"unknown heading, add it to PLACE: {line.strip()}")
            cur = [key, dest, [line]]
            sections.append(cur)
        elif cur is None:
            head.append(line)
        else:
            cur[2].append(line)
    seen = [s[0] for s in sections]
    missing = [k for k in PLACE if k not in seen]
    if missing or len(seen) != len(set(seen)):
        sys.exit(f"headings missing or repeated: {missing or seen}")
    # nothing lost: the pieces put back together are the file
    if "".join(head) + "".join("".join(s[2]) for s in sections) != src:
        sys.exit("internal error: the pieces do not make the file")

    out = {KEEP: list(head)}
    for path, (title, _) in DOCS.items():
        out[path] = [f"# {title}\n\n", "Часть описания Resin Slicer, оглавление в [README](../README.md).\n\n"]
    for path, key in FIRST.items():
        for s in sections:
            if s[0] == key:
                out[path].append(relink("".join(s[2])))
    for key, dest, body in sections:
        if dest == KEEP:
            if key == "## Чего ещё нет":  # the list of the docs goes before it
                out[KEEP].append("## Документация\n\n")
                for path, (title, what) in DOCS.items():
                    out[KEEP].append(f"* [{title}]({path}): {what}.\n")
                out[KEEP].append("* [Сборка из исходников](docs/building.md), "
                                 "[история изменений](CHANGELOG.md), "
                                 "[разбор поддержек Lychee](docs/HANDBOOK_supports_lychee.md).\n\n")
            out[KEEP].append("".join(body))
        elif FIRST.get(dest) != key:
            text = "".join(body)
            if key.startswith("### "):  # a part of a section becomes a section of its own file
                text = text.replace("### ", "## ", 1)
            out[dest].append(relink(text))
    for path, parts in out.items():
        text = "".join(parts)
        text = re.sub(r"\n{3,}", "\n\n", text).rstrip("\n") + "\n"
        Path(path).parent.mkdir(parents=True, exist_ok=True)
        Path(path).write_text(text, encoding="utf-8")
        print(f"{path}: {len(text.encode('utf-8'))} bytes")


if __name__ == "__main__":
    main()
