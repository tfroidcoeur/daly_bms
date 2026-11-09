#!/usr/bin/env python3
"""Report broken relative links in the repo's Markdown files.

Checks every [text](target) and ![alt](target) whose target is a relative
path (http(s), mailto and pure #anchors are skipped). The target is resolved
against the Markdown file's own directory and must exist. Exit status 1 if
anything is broken.

Usage: tools/check-links.py [root]   (default: the repo root)
"""
import pathlib
import re
import sys

LINK = re.compile(r'!?\[[^\]]*\]\(([^)\s]+)(?:\s+"[^"]*")?\)')
SKIP_DIRS = {'.git', 'build', 'managed_components', '.claude', '_deps'}


def md_files(root):
    for p in root.rglob('*.md'):
        if not SKIP_DIRS.intersection(p.relative_to(root).parts):
            yield p


def strip_code(text):
    text = re.sub(r'```.*?```', '', text, flags=re.S)
    return re.sub(r'`[^`\n]*`', '', text)


def main():
    root = pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else
                        pathlib.Path(__file__).resolve().parent.parent)
    broken = 0
    for md in sorted(md_files(root)):
        for m in LINK.finditer(strip_code(md.read_text(encoding='utf-8'))):
            target = m.group(1)
            if re.match(r'^(https?:|mailto:|#)', target):
                continue
            path = target.split('#', 1)[0]
            if not path:
                continue
            if not (md.parent / path).exists():
                print(f'{md.relative_to(root)}: broken link -> {target}')
                broken += 1
    print(f'{broken} broken link(s)')
    return 1 if broken else 0


if __name__ == '__main__':
    sys.exit(main())
