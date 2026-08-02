#!/usr/bin/env python3
"""Catch a class member renamed in the header but not at its uses.

WHY THIS EXISTS
---------------
A repo-wide rename to `_snake_case` members renamed the declarations and
missed 228 uses across 18 driver files. Every one was a compile error, and
none was noticed, because the verification at the time checked that structure
and string literals were preserved — which they were. It checked the wrong
property.

This checks the right one: for every member `_x`, is a bare `x` still used in
the matching .cpp with nothing local declaring it?

Run:  python3 tools/check-member-naming.py [paths...]
Exit: 1 if anything is found.
"""

import glob
import pathlib
import re
import sys


def code_only(text: str) -> str:
    """Blank comments and every literal form, preserving offsets exactly.

    Raw string literals matter: one driver embeds an HTML page full of
    apostrophes, and a tokenizer that treats those as char literals
    desynchronises and starts editing inside strings.
    """
    out: list[str] = []
    i, n = 0, len(text)

    def blank(s: str) -> None:
        out.append("".join("\n" if ch == "\n" else " " for ch in s))

    while i < n:
        c = text[i]
        raw = re.match(r'(?:u8|u|U|L)?R"([^ ()\\\t]{0,16})\(', text[i:])
        if raw:
            close = ")" + raw.group(1) + '"'
            end = text.find(close, i + raw.end())
            end = n if end == -1 else end + len(close)
            blank(text[i:end])
            i = end
            continue
        if c == "/" and i + 1 < n and text[i + 1] == "/":
            j = text.find("\n", i)
            j = n if j == -1 else j
            blank(text[i:j])
            i = j
            continue
        if c == "/" and i + 1 < n and text[i + 1] == "*":
            j = text.find("*/", i + 2)
            j = n if j == -1 else j + 2
            blank(text[i:j])
            i = j
            continue
        if c in "\"'":
            j = i + 1
            while j < n and text[j] != c:
                if text[j] == "\\":
                    j += 1
                j += 1
            j = min(j + 1, n)
            blank(text[i:j])
            i = j
            continue
        out.append(c)
        i += 1
    return "".join(out)


def check(roots: list[str]) -> int:
    problems = []
    headers = []
    for root in roots:
        headers += glob.glob(f"{root}/**/*.h", recursive=True)

    for hdr in sorted(set(headers)):
        h = pathlib.Path(hdr)
        hcode = code_only(h.read_text())
        members = sorted(
            set(
                re.findall(
                    r"^\s+[\w:<>\*&\[\]]+\s+_(\w+)\s*(?:\[[^\]]*\])?\s*(?:=[^;]*)?;",
                    hcode,
                    re.M,
                )
            )
        )
        cpp = h.with_suffix(".cpp")
        if not members or not cpp.exists():
            continue

        ccode = code_only(cpp.read_text())
        if len(ccode) != len(cpp.read_text()):
            problems.append(f"{cpp}: tokenizer offset drift (report this)")
            continue

        lines = ccode.split("\n")
        for m in members:
            if len(m) < 3:
                continue
            # A local or parameter with the same name makes it ambiguous; the
            # author meant the local, so leave it be.
            if re.search(
                r"(?:[\w:<>\*&]+[\s\*&]+)" + re.escape(m) + r"\s*(?:\[[^\]]*\])?\s*[;,=\)]",
                ccode,
            ):
                continue
            for i, line in enumerate(lines, 1):
                if re.search(r"(?<![\w.>])" + re.escape(m) + r"(?![\w])", line):
                    problems.append(f"{cpp}:{i}: '{m}' should be '_{m}' (member of {h.name})")

    for p in problems:
        print(p)
    if problems:
        print(f"\n{len(problems)} member-naming mismatches. Each one is a compile error.")
        return 1
    print("member naming: clean")
    return 0


if __name__ == "__main__":
    sys.exit(check(sys.argv[1:] or ["components", "devices"]))
