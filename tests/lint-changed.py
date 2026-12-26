#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""checkpatch and, when asked, other analysers, on this fork's own lines.

usage: tests/lint-changed.py [--tidy BUILDDIR] [--analyze] [base]

--tidy adds clang-tidy, --analyze adds cppcheck (C) and shellcheck (shell).

base defaults to the QEMU release the branch is on.  Only findings on lines
whose last commit is this project's are reported, so code as it was taken over
and QEMU's own, merged from a release, are not.  In the files listed in
docs/radeon/taken-over.txt our lines keep the style around them, so as not to
mix two in one file: checkpatch is not applied to those, clang-tidy is.
Exit status 1 if there is a finding.
"""
import json
import os
import re
import shutil
import subprocess
import sys

RELEASE = '88504569ca0b'  # v11.2.0, the release the branch is on
AUTHOR = 'Deaves'
TAKEN_OVER = 'docs/radeon/taken-over.txt'
# Findings that are kept: files, what the tool says, why.
EXCUSED = (
    (r'r300_metal_cache\.h', r"before open square bracket|arch",
     'Objective-C, which checkpatch reads as C'),
    (r'target/ppc/fastfp\.h', r"around that '-'|parenthesis",
     'a hexadecimal floating constant, 0x1p-900, read as a subtraction'),
    (r'ppc_mac_gpu_switches\.h', r'complex values',
     'an X-macro that makes the constants of an enum: each ends in a comma'),
    (r'tests/ppc-(fp|vmx)/.*\.(c|S|ld)', r'.',
     'guest programs: assembler lists and macros that expand to case labels'),
    (r'r300_pvs\.c', r'CastIntegerToAddressAtReturn',
     'the return value is a row of a table of float[4]; cppcheck misreads it'),
    (r'tests/', r'assertWithSideEffect',
     'tests keep their assertions: QEMU refuses to build with NDEBUG'),
)


def git(*args):
    return subprocess.run(('git',) + args, check=True, text=True,
                          errors='replace', capture_output=True).stdout


def our_lines(path, ours):
    """Numbers of the lines of path that one of our commits wrote last."""
    out = git('blame', '-s', '-l', f'{RELEASE}..HEAD', '--', path).splitlines()
    return {n for n, line in enumerate(out, 1)
            if line.split()[0] in ours}


def checkpatch(diff):
    out = subprocess.run(
        ['perl', 'scripts/checkpatch.pl', '--no-signoff', '--no-summary', '-'],
        input=diff, text=True, errors='replace', capture_output=True).stdout
    for block in re.split(r'^(?=ERROR:|WARNING:)', out, flags=re.M):
        if not block.startswith(('ERROR:', 'WARNING:')):
            continue
        message = block.splitlines()[0]
        where = re.search(r'FILE: (\S+?):(\d+):', block)
        new = re.search(r"(?:New file|new file) '([^']+)'", message)
        if where:
            yield where[1], int(where[2]), message
        elif new and 'SPDX' in message:
            yield new[1], 1, message


def tidy(diff, build):
    tool = shutil.which('clang-tidy-diff-19.py') or \
        shutil.which('clang-tidy-diff.py') or shutil.which('clang-tidy-diff')
    if not tool:
        sys.exit('clang-tidy-diff is not installed')
    out = subprocess.run(
        [tool, '-p1', '-path', build, '-quiet', '-checks=-*,clang-analyzer-*,'
         '-clang-analyzer-security.insecureAPI.'
         'DeprecatedOrUnsafeBufferHandling',
         '-extra-arg=-Wno-unknown-warning-option'],
        input=diff, text=True, capture_output=True).stdout
    root = os.path.realpath(git('rev-parse', '--show-toplevel').strip())
    for hit in re.finditer(r'^(\S+?):(\d+):\d+: (?:warning|error): (.*)$',
                           out, re.M):
        # Relative names are relative to the build folder.
        path = os.path.realpath(os.path.join(build, hit[1]))
        path = os.path.relpath(path, root)
        # git knows nothing of generated or system files.
        if not path.startswith('..') and git('ls-files', '--', path):
            yield path, int(hit[2]), hit[3]


def analyze(paths):
    """cppcheck and shellcheck over whole files; main() keeps our lines."""
    for tool in ('cppcheck', 'shellcheck'):
        if not shutil.which(tool):
            sys.exit(f'{tool} is not installed')
    runs = (
        (('cppcheck', '--quiet', '--enable=warning,portability', '--std=c11',
          '--template={file}:{line}: {message} [{id}]',
          '--suppress=missingIncludeSystem', '--suppress=missingInclude',
          '--suppress=unknownMacro', '--suppress=syntaxError'),
         [p for p in paths if p.endswith('.c')]),
        (('shellcheck', '--format=gcc', '-x', '--source-path=SCRIPTDIR'),
         [p for p in paths if p.endswith('.sh')]),
    )
    for command, files in runs:
        if not files:
            continue
        r = subprocess.run(command + tuple(files), text=True,
                           capture_output=True)
        for hit in re.finditer(r'^([^:\n]+):(\d+):(?:\d+:)? (.*)$',
                               r.stdout + r.stderr, re.M):
            if hit[1] in files:     # not cppcheck's notes on no file
                yield hit[1], int(hit[2]), hit[3]


def main():
    args = sys.argv[1:]
    build = None
    if args[:1] == ['--tidy']:
        build, args = args[1], args[2:]
    analysers = args[:1] == ['--analyze']
    if analysers:
        args = args[1:]
    base = args[0] if args else RELEASE
    ours = set(git('rev-list', '--no-merges', f'--author={AUTHOR}',
                   f'{RELEASE}..HEAD').split())
    diff = git('diff', f'{base}...HEAD')
    with open(TAKEN_OVER) as f:
        taken = {line.strip() for line in f
                 if line.strip()[:1] not in ('', '#')}
    found = [hit for hit in checkpatch(diff) if hit[0] not in taken]
    if build:
        with open(f'{build}/compile_commands.json') as f:
            built = {os.path.realpath(os.path.join(c['directory'], c['file']))
                     for c in json.load(f)}
        sources = [p for p in git('diff', '--name-only',
                                  f'{base}...HEAD').split()
                   if p.endswith('.c') and os.path.realpath(p) in built]
        if sources:
            found += tidy(git('diff', f'{base}...HEAD', '--', *sources), build)
    if analysers:
        found += analyze(git('diff', '--name-only', '--diff-filter=d',
                             f'{base}...HEAD').split())
    found = [hit for hit in found
             if not any(re.search(path, hit[0]) and re.search(what, hit[2])
                        for path, what, _ in EXCUSED)]
    lines = {}
    bad = 0
    for path, number, message in found:
        if path not in lines:
            lines[path] = our_lines(path, ours)
        if number in lines[path]:
            print(f'{path}:{number}: {message}')
            bad += 1
    print(f'{bad} findings on our lines')
    sys.exit(1 if bad else 0)


if __name__ == '__main__':
    main()
