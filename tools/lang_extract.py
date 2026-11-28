#!/usr/bin/env python3
"""Writes assets/lang/english.json: every piece of text Hearthshop shows, as written in the code.

The text is found where the code marks it: Lang::T("..."), Lang::F("..."), Lang::N("...") and LANG_N("...") in src/,
the catalog's names in src/plugin/EspIds.h, and t("..."), tf("...") and N("...") in the Magelight pages' scripts
(assets/magelight; not their sample data, mock.js). Each line of the file is "English": "English"; a translation is a
copy with the right-hand sides translated (see TRANSLATING.md).

    python3 tools/lang_extract.py           write it
    python3 tools/lang_extract.py --check   fail (exit 1) if it's out of date with the code
"""
import json
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
OUT = ROOT / 'assets' / 'lang' / 'english.json'
MARK = re.compile(r'\b(?:Lang::[TFN]|LANG_N)\(\s*"')
LITERAL = re.compile(r'"((?:[^"\\\n]|\\.)*)"')
GAP = re.compile(r'(?:\s|//[^\n]*\n|/\*.*?\*/)*', re.S)
JS_CALL = re.compile(r'(?<![\w.$])(?:t|tf|N)\(\s*"((?:[^"\\\n]|\\.)*)"')
CATALOG = re.compile(r'\{\s*0x[0-9A-Fa-f]+,\s*(?:true|false),\s*Cat::\w+,\s*"((?:[^"\\]|\\.)*)",\s*"((?:[^"\\]|\\.)*)"\s*\}')


def unescape(body):
    """A C++ string literal's body as the text it makes (\\xHH bytes, UTF-8 as written)."""
    out = bytearray()
    i = 0
    simple = {'n': 10, 't': 9, 'r': 13, '0': 0, '"': 34, "'": 39, '\\': 92, '?': 63, 'a': 7, 'b': 8, 'f': 12, 'v': 11}
    while i < len(body):
        c = body[i]
        if c == '\\' and i + 1 < len(body):
            d = body[i + 1]
            if d == 'x':
                m = re.match(r'[0-9A-Fa-f]{1,2}', body[i + 2:])
                out.append(int(m.group(0), 16))
                i += 2 + len(m.group(0))
                continue
            if d in '01234567' and re.match(r'[0-7]{1,3}', body[i + 1:]).group(0) != '0':
                m = re.match(r'[0-7]{1,3}', body[i + 1:])
                out.append(int(m.group(0), 8))
                i += 1 + len(m.group(0))
                continue
            out.append(simple.get(d, ord(d)))
            i += 2
            continue
        out += c.encode('utf-8')
        i += 1
    return out.decode('utf-8')


def literals_at(src, pos):
    """The string literal starting at pos and any next to it (joined, as the compiler joins them)."""
    parts = []
    while True:
        m = LITERAL.match(src, pos)
        if not m:
            break
        parts.append(unescape(m.group(1)))
        pos = GAP.match(src, m.end()).end()
    return ''.join(parts)


def strip_comments(src):
    # (blanked, not removed, so positions hold; strings left alone)
    out = []
    i, n = 0, len(src)
    while i < n:
        if src.startswith('//', i):
            j = src.find('\n', i)
            j = n if j < 0 else j
            out.append(' ' * (j - i))
            i = j
        elif src.startswith('/*', i):
            j = src.find('*/', i + 2)
            j = n if j < 0 else j + 2
            out.append(re.sub(r'[^\n]', ' ', src[i:j]))
            i = j
        elif src[i] == '"':
            m = LITERAL.match(src, i)
            j = m.end() if m else i + 1
            out.append(src[i:j])
            i = j
        elif src[i] == "'" and i + 2 < n:
            m = re.match(r"'(?:[^'\\\n]|\\.)+'", src[i:])
            j = i + (m.end() if m and not src[i - 1].isalnum() else 1)
            out.append(src[i:j])
            i = j
        else:
            out.append(src[i])
            i += 1
    return ''.join(out)


def collect():
    seen = {}
    files = sorted((ROOT / 'src').rglob('*.cpp')) + sorted((ROOT / 'src').rglob('*.h'))
    for f in files:
        if f.name in ('Lang.h', 'Lang.cpp'):
            continue
        src = strip_comments(f.read_text(encoding='utf-8'))
        for m in MARK.finditer(src):
            text = literals_at(src, m.end() - 1)
            if text and text not in seen:
                seen[text] = f.relative_to(ROOT).as_posix()
    for f in sorted((ROOT / 'assets' / 'magelight').rglob('*.js')):
        if f.name == 'mock.js':
            continue
        for m in JS_CALL.finditer(f.read_text(encoding='utf-8')):
            text = json.loads('"' + m.group(1) + '"')
            if text and text not in seen:
                seen[text] = f.relative_to(ROOT).as_posix()
    espids = (ROOT / 'src' / 'plugin' / 'EspIds.h').read_text(encoding='utf-8')
    for name, sub in CATALOG.findall(espids):
        for t in (unescape(name), unescape(sub)):
            if t and t not in seen:
                seen[t] = 'src/plugin/EspIds.h'
    return seen


def check_blanks():
    """Each Lang::F's {blanks} against the fmt::arg names given it: a blank with no argument would show English."""
    bad = []
    for f in sorted((ROOT / 'src').rglob('*.cpp')):
        src = strip_comments(f.read_text(encoding='utf-8'))
        for m in re.finditer(r'Lang::F\(\s*"', src):
            i = j = m.end() - 2
            depth = 0
            while j < len(src):
                if src[j] == '"':
                    j = LITERAL.match(src, j).end()
                    continue
                depth += src[j] == '('
                depth -= src[j] == ')'
                if depth == 0:
                    break
                j += 1
            text = literals_at(src, m.end() - 1)
            blanks = set(re.findall(r'\{([A-Za-z_]\w*)(?::[^}]*)?\}', text))
            given = set(re.findall(r'fmt::arg\(\s*"(\w+)"', src[i:j + 1]))
            if blanks != given or re.search(r'\{(:[^}]*)?\}', text):
                bad.append(f'{f.relative_to(ROOT).as_posix()}:{src.count(chr(10), 0, m.start()) + 1}: "{text}" has {sorted(blanks)}, given {sorted(given)}')
    for b in bad:
        print(b)
    return not bad


def render(seen):
    head = {
        '_language': 'English',
        '_about': 'Every piece of text Hearthshop shows. Made by tools/lang_extract.py from the code: do not edit. To translate, '
                  'copy this file to <your language>.json (the game\'s language, as in Skyrim.ini\'s sLanguage, e.g. french.json) '
                  'and translate the right-hand side of each line. See TRANSLATING.md.',
        '_font': '',
        '_glyphs': '',
    }
    body = dict(head)
    for t in seen:
        body[t] = t
    return json.dumps(body, ensure_ascii=False, indent=1) + '\n'


def main():
    if not check_blanks():
        print('Lang::F: every {blank} needs a fmt::arg of its name, and every {} a name')
        return 1
    text = render(collect())
    if '--check' in sys.argv:
        old = OUT.read_text(encoding='utf-8') if OUT.exists() else ''
        if old != text:
            print(f'{OUT.relative_to(ROOT)} is out of date with the code: run python3 tools/lang_extract.py')
            return 1
        print(f'{OUT.relative_to(ROOT)} is up to date ({len(json.loads(text)) - 4} lines)')
        return 0
    OUT.parent.mkdir(parents=True, exist_ok=True)
    OUT.write_text(text, encoding='utf-8', newline='\n')
    print(f'wrote {OUT.relative_to(ROOT)}: {len(json.loads(text)) - 4} lines to translate')
    return 0


if __name__ == '__main__':
    sys.exit(main())
