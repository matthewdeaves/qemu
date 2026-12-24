#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""The one table of debug switches matches the code and the README.

Run: python3 tests/r300/test_debug_switches.py
"""
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[2]
TABLE = ROOT / 'hw/display/ppc_mac_gpu_switches.h'
SOURCES = [
    *ROOT.glob('hw/display/ppc_mac_gpu*.[cm]'),
    *ROOT.glob('hw/display/r300/*.[cm]'),
    ROOT / 'hw/audio/screamer.c',
    ROOT / 'target/ppc/fpu_helper.c',
    ROOT / 'target/ppc/int_helper.c',
]

table = set(re.findall(r'^\s*\{ "([A-Z0-9_]+)",', TABLE.read_text(), re.M))
read = set()
for path in SOURCES:
    read |= set(re.findall(r'(?:getenv|TRACE_ON)\(\s*"([A-Z0-9_]+)"',
                           path.read_text()))
read.discard('HOME')

readme = (ROOT / 'README.radeon-9700.md').read_text()
listed = set(re.findall(r'^\| `([A-Z0-9_]+)` \|', readme, re.M))

problems = [f'{what}: {", ".join(sorted(names))}' for what, names in (
    ('read by the code but not in the table', read - table),
    ('in the table but read nowhere', table - read),
    ('in the table but not in the README', table - listed),
    ('in the README but not in the table', listed - table),
) if names]
assert not problems, '\n'.join(problems)
print(f'{len(table)} debug switches agree')
