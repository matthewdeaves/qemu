#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""The one table of debug switches matches the code and the README.

Run: python3 tests/r300/test_debug_switches.py
"""
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[2]
TABLE = ROOT / 'hw/display/ppc_mac_gpu_switches.h'
CARD = [ROOT / 'hw/display/ppc_mac_gpu.c',
        ROOT / 'hw/display/ppc_mac_gpu_metal.m']
# built without the card, so they ask the environment themselves
OTHERS = [*ROOT.glob('hw/display/r300/*.[cm]'),
          ROOT / 'hw/audio/screamer.c',
          ROOT / 'target/ppc/fpu_helper.c',
          ROOT / 'target/ppc/int_helper.c']

text = TABLE.read_text().replace('\\\n', ' ')
table = {}
for m in re.finditer(r'\bX\((\w+),\s*"([^"]*)",\s*"([^"]*)",\s*(true|false)\)',
                     text):
    name, meaning, unset, live = m.groups()
    table['PPCMAC_' + name] = (meaning, unset,
                               'yes' if live == 'true' else 'no')

read = set()
problems = []
for path in CARD:
    code = path.read_text()
    read |= {'PPCMAC_' + n for n in
             re.findall(r'PPCMAC_(?:SW|ON)\((\w+)\)', code)}
    for arg in re.findall(r'getenv\(([^)]*)\)', code):
        if arg not in ('"HOME"', 'ppc_mac_gpu_switches[i].name', ''):
            problems.append(f'{path.name}: getenv({arg}) beside the table')
for path in OTHERS:
    read |= set(re.findall(r'getenv\(\s*"([A-Z0-9_]+)"', path.read_text()))

readme = (ROOT / 'README.radeon-9700.md').read_text()
listed = {m[0]: m[1:] for m in re.findall(
    r'^\| `(PPCMAC_\w+)` \| (.*?) \| (.*?) \| (yes|no) \|$', readme, re.M)}

problems += [f'{what}: {", ".join(sorted(names))}' for what, names in (
    ('read by the code but not in the table', read - table.keys()),
    ('in the table but read nowhere', table.keys() - read),
    ('in the table but not in the README', table.keys() - listed.keys()),
    ('in the README but not in the table', listed.keys() - table.keys()),
    ('the README row says something else than the table',
     {n for n in table.keys() & listed.keys() if table[n] != listed[n]}),
) if names]
assert table, 'no table found'
assert not problems, '\n'.join(problems)
print(f'{len(table)} debug switches agree')
