#!/usr/bin/env python3
"""Checks the interface (ui/) without running it.

  - what every module imports exists, and is exported there; nothing written is left unused
  - every text has the same places to fill in both languages, exists where it is asked for, and
    is used somewhere; French texts have their no-break spaces
  - every setting of the schema is in exactly one place (js/lib/settings-map.js)
  - index.html asks at once for all the modules of the first screen

    python tools/check_ui.py          what is wrong; the exit code is 1 when something is
    python tools/check_ui.py --all    the same, with every unused text
    python tools/check_ui.py --fix    also writes the list of modules of index.html, and removes
                                      the texts nothing uses any more
"""
import json
import re
import sys
from pathlib import Path

UI = Path(__file__).resolve().parent.parent / "ui"
FIX = "--fix" in sys.argv[1:]
problems = []


def read(path):
    return path.read_text(encoding="utf-8")


def bare(text):
    """The same text without its comments (their words are not code)."""
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)
    return re.sub(r"(^|[\s;{}(),])//[^\n]*", r"\1", text)


# ------------------------------------------------------------------ modules
modules = {p.relative_to(UI).as_posix(): bare(read(p)) for p in sorted((UI / "js").rglob("*.js"))}
modules |= {p.relative_to(UI).as_posix(): bare(read(p)) for p in sorted((UI / "i18n").glob("*.js"))}
modules |= {p.relative_to(UI).as_posix(): read(p) for p in sorted((UI / "vendor").glob("*.js"))}
VENDOR = {name for name in modules if name.startswith("vendor/")}


def resolve(name, spec):
    base = (UI / name).parent
    return (base / spec).resolve().relative_to(UI.resolve()).as_posix()


def exports(text):
    found = set(re.findall(r"export\s+(?:async\s+)?(?:function\*?|const|let|class)\s+([\w$]+)", text))
    for group in re.findall(r"export\s*\{([^}]*)\}", text):
        found |= {part.split(" as ")[-1].strip() for part in group.split(",") if part.strip()}
    if re.search(r"export\s+default", text):
        found.add("default")
    return found


static, lazy = {}, {}
for name, text in modules.items():
    static[name], lazy[name] = [], []
    if name in VENDOR:
        continue
    for names, spec in re.findall(r"(?:import|export)\s*(?:([\w$*\s{},]+?)\s*from\s*)?'(\.[^']+)'", text):
        target = resolve(name, spec)
        static[name].append(target)
        if target not in modules:
            problems.append(f"{name}: imports {spec}, which does not exist")
            continue
        wanted = re.search(r"\{([^}]*)\}", names or "")
        if wanted and target not in VENDOR:
            there = exports(modules[target])
            star = "export *" in modules[target]
            for part in wanted.group(1).split(","):
                one = part.split(" as ")[0].strip()
                if one and one not in there and not star:
                    problems.append(f"{name}: imports {one} from {spec}, which does not export it")
                local = part.split(" as ")[-1].strip()
                if local and len(re.findall(r"(?:(?<![\w$.'-])|(?<=\.\.\.))" + re.escape(local) + r"(?![\w$'-])", text)) < 2:
                    problems.append(f"{name}: imports {local} and does not use it")
    for spec in re.findall(r"import\('(\.[^']+)'\)", text):
        target = resolve(name, spec)
        lazy[name].append(target)
        if target not in modules:
            problems.append(f"{name}: loads {spec}, which does not exist")


def closure(first, with_lazy):
    seen, left = [], [first]
    while left:
        name = left.pop(0)
        if name in seen or name not in modules:
            continue
        seen.append(name)
        left += static[name] + (lazy[name] if with_lazy else [])
    return seen


reached = set(closure("js/main.js", True)) | {"i18n/fr.js", "i18n/en.js"}
for name in modules:
    if name not in reached:
        problems.append(f"{name}: nothing uses it")

for name, text in modules.items():
    if name in VENDOR or name.startswith("i18n/"):
        continue
    for one in sorted(exports(text)):
        word = re.compile(r"(?:(?<![\w$.'-])|(?<=\.\.\.)|(?<='))" + re.escape(one) + r"(?![\w$-])")
        if len(word.findall(text)) < 2 and not any(word.search(other) for where, other in modules.items() if where != name and where not in VENDOR):
            problems.append(f"{name}: {one} is exported and nothing uses it")

styles = {p.stem for p in (UI / "css").glob("*.css")}
asked = {"app"}
for text in modules.values():
    asked |= {s for group in re.findall(r"\[((?:'[a-z]+'(?:, )?)+)\]", text) for s in re.findall(r"'([a-z]+)'", group)} & styles
    asked |= set(re.findall(r"(?:useStyle|style)\('([a-z]+)'\)", text))
for name in sorted(styles - asked):
    problems.append(f"css/{name}.css: nothing uses it")

# ------------------------------------------------------------------ the first screen's modules
index = UI / "index.html"
page = read(index)
first = [m for m in closure("js/main.js", False) if m != "js/main.js" and not m.startswith("i18n/") and "/mock/" not in m]
block = "<!-- start modules -->\n" + "".join(f'<link rel="modulepreload" href="{m}">\n' for m in first) + "<!-- /start modules -->"
now = re.search(r"<!-- start modules -->.*?<!-- /start modules -->", page, re.S)
if not now:
    problems.append("index.html: the place of the list of modules is gone")
elif now.group(0) != block:
    if FIX:
        index.write_text(page.replace(now.group(0), block), encoding="utf-8", newline="\n")
        print(f"index.html: {len(first)} modules written")
    else:
        problems.append("index.html: its list of modules is not up to date (--fix writes it)")

# ------------------------------------------------------------------ texts
ENTRY = re.compile(r"^\s*'((?:[^'\\]|\\.)+)':\s*'((?:[^'\\]|\\.)*)',?\s*$", re.M)
texts = {lang: dict(ENTRY.findall(read(UI / "i18n" / f"{lang}.js"))) for lang in ("fr", "en")}
for lang in texts:
    keys = re.findall(r"^\s*'((?:[^'\\]|\\.)+)':", read(UI / "i18n" / f"{lang}.js"), re.M)
    for key in sorted({k for k in keys if keys.count(k) > 1}):
        problems.append(f"i18n/{lang}.js: {key} is there twice")
    for key in keys:
        if key not in texts[lang]:
            problems.append(f"i18n/{lang}.js: {key} is not on one line")
for key in sorted(texts["fr"].keys() ^ texts["en"].keys()):
    problems.append(f"i18n: {key} is only in {'fr' if key in texts['fr'] else 'en'}")
for key in texts["fr"].keys() & texts["en"].keys():
    places = [set(re.findall(r"\{(\w+)\}", texts[lang][key])) for lang in ("fr", "en")]
    if places[0] != places[1]:
        problems.append(f"i18n: {key} does not have the same places to fill in both languages")
for key, value in texts["fr"].items():
    if re.search(r" [;:!?»]", value) or re.search(r"« ", value):
        problems.append(f"i18n/fr.js: {key} has an ordinary space where a no-break one goes")

code = {name: text for name, text in modules.items() if name.startswith("js/") and "/mock/" not in name and name not in VENDOR}
whole = "\n".join(code.values())
literal = set(re.findall(r"'([a-zA-Z][\w-]*(?:\.[\w-]+)+)'", whole)) | set(re.findall(r"\bt\('([\w.-]+)'", whole))
patterns = set()
for template in re.findall(r"`([a-zA-Z][\w.-]*\$\{[^`]*)`", whole):
    parts = re.split(r"\$\{(?:[^{}]|\{[^{}]*\})*\}", template)
    if "." in template and all(re.fullmatch(r"[\w.-]*", part) for part in parts):
        patterns.add(re.compile(r"[\w.-]+".join(re.escape(part) for part in parts)))
for key in sorted(set(re.findall(r"\b(?:t|has)\('([\w.-]+)'", whole)) - set(texts["fr"])):
    problems.append(f"i18n: {key} is asked for and does not exist")
for key in sorted({k for k in re.findall(r"\btn\('([\w.-]+)'", whole)}):
    for form in ("one", "other"):
        if f"{key}.{form}" not in texts["fr"]:
            problems.append(f"i18n: {key}.{form} is asked for and does not exist")
counted = {f"{key}.{form}" for key in re.findall(r"\btn\('([\w.-]+)'", whole) for form in ("one", "other")}
unused = [key for key in texts["fr"] if key not in literal and key not in counted and not any(p.fullmatch(key) for p in patterns)]
if unused and FIX:
    for lang in ("fr", "en"):
        path = UI / "i18n" / f"{lang}.js"
        text = read(path)
        for key in unused:
            text = re.sub(r"^\s*'" + re.escape(key) + r"':.*\n", "", text, flags=re.M)
        path.write_text(text, encoding="utf-8", newline="\n")
    print(f"i18n: {len(unused)} unused texts removed")
elif unused:
    problems.append(f"i18n: {len(unused)} texts are not used (--fix removes them): {', '.join(unused if '--all' in sys.argv else unused[:12])}{'...' if len(unused) > 12 else ''}")

# ------------------------------------------------------------------ settings
schema = json.loads(read(UI / "data" / "settings.schema.json"))
items = {item["key"]: item for section in schema["sections"] for group in section["groups"] for item in group["items"]}
# (what is not a setting of the schema is apart: OWN_PLACES)
places = re.findall(r"'([a-z]+\.\w+)'", re.sub(r"export const OWN_PLACES = \[.*?\n\];", "", modules["js/lib/settings-map.js"], flags=re.S))
for key, item in items.items():
    count = places.count(key)
    if item.get("scope") == "profile":
        if count:
            problems.append(f"settings: {key} belongs to the stream profiles, and is also in the settings")
    elif count != 1:
        problems.append(f"settings: {key} is in {count} places")
for key in places:
    if key not in items:
        problems.append(f"settings: {key} is not in the schema")
section_keys = {f"set.{s}" for s in re.findall(r"^    id: '(\w+)'|^  \{ id: '(\w+)'", modules["js/lib/settings-map.js"], re.M) for s in s if s}
for key in section_keys - set(texts["fr"]):
    problems.append(f"i18n: {key} (the name of a section) does not exist")

size = sum((UI / m).stat().st_size for m in first) + (UI / "js/main.js").stat().st_size
print(f"{len(modules)} modules ({len(first) + 1} for the first screen, {size // 1024} KB), {len(texts['fr'])} texts, {len(items)} settings")
for line in problems:
    print("-", line)
sys.exit(1 if problems else 0)
