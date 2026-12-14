#!/usr/bin/env python3
"""Rebuilds ../install.ps1 from install.template.ps1 and usagebuddy.py.

Run this after changing either of them:

    python3 windows-helper/src/make-installer.py
"""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
TEMPLATE = os.path.join(HERE, "install.template.ps1")
SOURCE = os.path.join(HERE, "usagebuddy.py")
OUTPUT = os.path.join(os.path.dirname(HERE), "install.ps1")
MARKER = "__PYTHON_SOURCE__"


def read(path):
    with open(path, encoding="utf-8") as handle:
        return handle.read()


def main():
    template = read(TEMPLATE)
    source = read(SOURCE).rstrip("\n")
    problems = []
    for name, text in (("install.template.ps1", template), ("usagebuddy.py", source)):
        if not text.isascii():
            problems.append(name + " must be ASCII: Windows PowerShell reads the installer as ANSI")
    if any(line.startswith("'@") for line in source.splitlines()):
        problems.append("usagebuddy.py must not have a line starting with '@ (it ends the here-string)")
    if template.count(MARKER) != 1:
        problems.append("install.template.ps1 must contain %s exactly once" % MARKER)
    if problems:
        print("\n".join(problems))
        return 1
    with open(OUTPUT, "w", encoding="ascii", newline="\n") as handle:
        handle.write(template.replace(MARKER, source))
    print("wrote", os.path.relpath(OUTPUT))
    return 0


if __name__ == "__main__":
    sys.exit(main())
