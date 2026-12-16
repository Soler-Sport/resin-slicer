#!/usr/bin/env python3
"""Moves Russian texts still written in app/ to short keys (data/lang/ru.json, en.json).

A branch from the time when the Russian text itself was the key brings such texts with it when it is merged.
Take our ru.json and en.json in the merge conflict, then:

  git show <branch>:data/lang/en.json > old_en.json
  python tools/lang_migrate.py --old-en old_en.json --names names.json

names.json gives keys to the texts ru.json does not have yet: {"Русский текст": "section.key"}, or
{"Русский текст": ["section.key", "English text"]} when old_en.json lacks it. Without a name nothing is written and
the texts are listed.
"""
import argparse
import glob
import json
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TOKEN = re.compile(r'//[^\n]*|/\*.*?\*/|R"(\w*)\(.*?\)\1"|"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])+\'', re.S)
CYRILLIC = re.compile('[а-яА-ЯёЁ]')
ESCAPES = {'n': '\n', 't': '\t', 'r': '\r', '0': '\0'}


def unquote(token):
    """The text of one C++ string literal."""
    if token[0] == 'R':
        return token[token.index('(') + 1:token.rindex(')')]
    out, i, body = bytearray(), 0, token[1:-1]
    while i < len(body):
        if body[i] != '\\':
            out += body[i].encode()
            i += 1
        elif body[i + 1] == 'x':
            digits = re.match('[0-9a-fA-F]+', body[i + 2:])[0]
            out.append(int(digits, 16) & 255)
            i += 2 + len(digits)
        else:
            out += ESCAPES.get(body[i + 1], body[i + 1]).encode()
            i += 2
    return out.decode('utf-8', 'replace')


def literals(source):
    """(start, end, text) of every string literal, neighbouring ones joined as the compiler joins them."""
    found = []
    for m in TOKEN.finditer(source):
        if m[0][0] in "/'":
            continue
        if found and not source[found[-1][1]:m.start()].strip():
            found[-1] = (found[-1][0], m.end(), found[-1][2] + unquote(m[0]))
        else:
            found.append((m.start(), m.end(), unquote(m[0])))
    return found


def read_json(path):
    if not path or not os.path.exists(path):
        return {}
    with open(path, encoding='utf-8') as f:
        return json.load(f)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--names')
    ap.add_argument('--old-en')
    args = ap.parse_args()
    sys.stdout.reconfigure(encoding='utf-8')
    paths = {code: os.path.join(ROOT, 'data', 'lang', code + '.json') for code in ('ru', 'en')}
    ru, en = read_json(paths['ru']), read_json(paths['en'])
    old_en = read_json(args.old_en)
    key_of = {text: key for key, text in ru.items()}
    problems = []
    for text, name in read_json(args.names).items():
        key, english = name if isinstance(name, list) else (name, old_en.get(text))
        if text in key_of:
            continue
        if key in ru:
            problems.append(f'key {key} is taken by: {ru[key]}')
        elif english is None:
            problems.append(f'no English text: {text}')
        key_of[text], ru[key], en[key] = key, text, english

    changed = {}
    for path in sorted(glob.glob(os.path.join(ROOT, 'app', '*.cpp')) + glob.glob(os.path.join(ROOT, 'app', '*.h'))):
        with open(path, encoding='utf-8', newline='') as f:
            source = f.read()
        out, at = [], 0
        for start, end, text in literals(source):
            before = source[at:start]
            call = re.search(r'(\bu8|lang::tr|QString::fromUtf8)\(\s*$', before)
            if text in key_of and (CYRILLIC.search(text) or (call and call[1] != 'QString::fromUtf8')):
                if call and call[1] == 'QString::fromUtf8':
                    before = before[:call.start()] + 'lang::tr('
                out += [before, '"' + key_of[text] + '"']
                at = end
            elif CYRILLIC.search(text):
                problems.append(f'{os.path.relpath(path, ROOT)}:{source.count(chr(10), 0, start) + 1}: no key: {text}')
            elif call and call[1] != 'QString::fromUtf8' and text not in ru:  # nothing to translate in it
                out += [before[:call.start()], 'QString::fromUtf8(', source[start:end]]
                at = end
        result = ''.join(out) + source[at:]
        if result != source:
            changed[path] = result
    if problems:
        sys.exit('\n'.join(problems) + '\nnothing written')
    for path, result in changed.items():
        with open(path, 'w', encoding='utf-8', newline='') as f:
            f.write(result)
    for code, texts in (('ru', ru), ('en', en)):
        with open(paths[code], 'w', encoding='utf-8') as f:
            json.dump(texts, f, ensure_ascii=False, indent=1, sort_keys=True)
            f.write('\n')
    print(f'{len(changed)} files changed, {len(ru)} keys')


if __name__ == '__main__':
    main()
