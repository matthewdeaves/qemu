#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Mutation testing of the code cut free as plain C: hw/display/r300 (with the
PM4 framing), Screamer's DMA copy, the PowerPC BAT arithmetic and the fast
path arithmetic (target/ppc/fastfp.h).

usage: tests/mutants.py [--comparisons] [workdir]    (default: build/mutants)

--comparisons mutates only the boundary comparisons (< <= > >=), where a
bounds check on what the guest sends goes wrong by one: a fifth of the run.
The programs are built with AddressSanitizer and the array bounds check, so
that a read one past the end of an array fails the test that makes it.

Needs clang-19 and Mull 0.40.  Each test program is built with every mutant
in it and run under mull-runner; a mutant is caught when any program fails.
Exit status 1 if fewer than 80 % are caught.  The survivors are listed by
file and line, and are in workdir/mutants.sqlite.

A whole run takes hours.
"""
import os
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
R300 = os.path.join(ROOT, 'hw/display/r300')
SOURCES = ['r300_state.c', 'r300_pvs.c', 'r300_us.c', 'r300_draw.c']
# Each program runs once per mutant.  test_cache fills the shader cache twice
# over, so the programs are built with a small one.
TESTS = ['test_pvs', 'test_us', 'test_draw', 'test_features', 'test_upload',
         'test_clear', 'test_vs_build', 'test_writeback', 'test_state_ports',
         'test_panther_resolve', 'test_limits', 'test_cache',
         'test_pm4_framing', 'test_us_alu', 'test_pvs_ref']
# Tests of plain C that lives in headers, one source file each
HEADER_TESTS = ['tests/audio/test_screamer_ring.c', 'tests/ppc-bat/bat_test.c']
MUTATE = """mutators: [%s]
excludePaths: [tests/, /usr/]
"""
MIN = 80


def main():
    args = sys.argv[1:]
    mutators = 'cxx_all, cxx_logical'
    if args[:1] == ['--comparisons']:
        mutators = 'cxx_boundary'
        del args[0]
    out = os.path.abspath(args[0] if args else
                          os.path.join(ROOT, 'build', 'mutants'))
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(out)
    config = os.path.join(out, 'mull.yml')
    with open(config, 'w') as f:
        f.write(MUTATE % mutators)
    os.environ['MULL_CONFIG'] = config
    os.environ['ASAN_OPTIONS'] = 'detect_leaks=0'    # the shader caches
    cc = ['clang-19', '-O2', '-g', '-grecord-command-line',
          '-DR300_US_CACHE_MAX=40', '-ffp-contract=off',
          '-fsanitize=address,bounds', '-fno-sanitize-recover=all',
          '-fpass-plugin=/usr/lib/mull-ir-frontend-19']
    objects = []
    for source in SOURCES:
        objects.append(os.path.join(out, source + '.o'))
        subprocess.check_call(cc + ['-c', os.path.join(R300, source),
                                    '-o', objects[-1]])
    programs = []
    for name in TESTS:
        programs.append(os.path.join(out, name))
        subprocess.check_call(
            cc + [os.path.join(ROOT, 'tests/r300', name + '.c'), *objects,
                  '-lm', '-o', programs[-1]])
    for source in HEADER_TESTS:
        name = os.path.basename(source)[:-2]
        programs.append(os.path.join(out, name))
        subprocess.check_call(
            cc + [os.path.join(ROOT, source), '-o', programs[-1]])
    programs.append(os.path.join(out, 'fastfp_test'))
    subprocess.check_call(
        cc + ['-I', os.path.join(ROOT, 'target/ppc'),
              os.path.join(ROOT, 'tests/ppc-fp/fastfp_test.c'),
              '-lm', '-o', programs[-1]])
    for program in programs:
        # One worker: the tests may share files.  Mull's own 30 ms minimum
        # cuts off good runs on a busy machine and counts them as caught.
        name = os.path.basename(program)
        print(name, flush=True)
        # fastfp_test needs no more than every mix of its special values and
        # a few others.
        extra = ['--', '200000'] if name == 'fastfp_test' else []
        subprocess.check_call(
            ['mull-runner-19', '--workers', '1', '--timeout', '120000',
             '--minimum-timeout', '2000', '--allow-surviving', '--no-output',
             '--reporters', 'SQLite', '--report-dir', out,
             '--report-name', 'mutants', program, *extra],
            cwd=os.path.join(ROOT, 'tests/r300'), stdout=subprocess.DEVNULL)
    result = subprocess.run(
        ['mull-reporter-19', '--mutation-score-threshold', str(MIN),
         os.path.join(out, 'mutants.sqlite')])
    sys.exit(result.returncode)


if __name__ == '__main__':
    main()
