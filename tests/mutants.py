#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Mutation testing of the code cut free as plain C: hw/display/r300 (with the
PM4 framing), Screamer's DMA copy, the PowerPC BAT arithmetic and the fast
path arithmetic (target/ppc/fastfp.h).

usage: tests/mutants.py [--comparisons] [--only FILE,...] [workdir]
       tests/mutants.py --score DATABASE
(default workdir: build/mutants)

--comparisons mutates only the boundary comparisons (< <= > >=), where a
bounds check on what the guest sends goes wrong by one: a fifth of the run.
The programs are built with AddressSanitizer and the array bounds check, so
that a read one past the end of an array fails the test that makes it.

--only mutates only the named files (sources of hw/display/r300, or headers).
Needs clang-19 and Mull 0.40.  Each test program is built with every mutant
in it and run under mull-runner; a mutant is caught when any program fails,
and the programs after that one do not run it again.
Exit status 1 if fewer than 80 % of the mutants of any file are caught.  The
survivors are listed in the form tests/mutants-excused.txt takes them, where a
mutant that no test can tell from the original is excused with its reason.
The results are in workdir/mutants.sqlite; --score reads them again.

A whole run takes hours.
"""
import os
import shutil
import sqlite3
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
R300 = os.path.join(ROOT, 'hw/display/r300')
SOURCES = ['r300_state.c', 'r300_pvs.c', 'r300_us.c', 'r300_draw.c',
           'r300_cp.c']
# Each program runs once per mutant.  test_cache fills the shader cache twice
# over, so the programs are built with a small one.
TESTS = ['test_pvs', 'test_us', 'test_pm4_framing', 'test_us_alu',
         'test_pvs_ref', 'test_state_ports', 'test_draw', 'test_features',
         'test_upload', 'test_clear', 'test_vs_build', 'test_writeback',
         'test_panther_resolve', 'test_limits', 'test_cache', 'test_cp_walk',
         'test_us_state']
# What a program is there to test; the other sources are linked without
# mutants, which spares running those it would never reach.  Not listed: all.
TESTS_OF = {
    'test_pvs': ['r300_pvs.c'],
    'test_pvs_ref': ['r300_pvs.c'],
    'test_us': ['r300_us.c', 'r300_state.c'],
    'test_us_alu': ['r300_us.c', 'r300_state.c'],
    'test_us_state': ['r300_us.c', 'r300_state.c'],
    'test_pm4_framing': [],
    'test_cp_walk': ['r300_cp.c'],
}
# Tests of plain C that lives in headers, one source file each
HEADER_TESTS = ['tests/audio/test_screamer_ring.c', 'tests/ppc-bat/bat_test.c',
                'tests/r300/test_2d_packet_headers.c']
MUTATE = """mutators: [%s]
excludePaths: [tests/, /usr/]
"""
MIN = 80
EXCUSED = os.path.join(ROOT, 'tests/mutants-excused.txt')


def main():
    args = sys.argv[1:]
    if args[:1] == ['--score']:
        sys.exit(score(args[1]))
    mutators = 'cxx_all, cxx_logical'
    if args[:1] == ['--comparisons']:
        mutators = 'cxx_boundary'
        del args[0]
    only = []
    if args[:1] == ['--only']:
        only = args[1].split(',')
        del args[:2]
    out = os.path.abspath(args[0] if args else
                          os.path.join(ROOT, 'build', 'mutants'))
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(out)
    config = os.path.join(out, 'mull.yml')
    with open(config, 'w') as f:
        f.write(MUTATE % mutators)
        if only:
            f.write('includePaths: [%s]\n' %
                    ', '.join("'.*/%s'" % name.replace('.', '[.]')
                              for name in only))
    os.environ['MULL_CONFIG'] = config
    os.environ['ASAN_OPTIONS'] = 'detect_leaks=0'    # the shader caches
    cc = ['clang-19', '-O2', '-g', '-grecord-command-line',
          '-DR300_US_CACHE_MAX=40', '-ffp-contract=off',
          '-fsanitize=address,bounds', '-fno-sanitize-recover=all',
          '-fpass-plugin=/usr/lib/mull-ir-frontend-19']
    mutated, plain = {}, {}
    for source in SOURCES:
        for objects, flags in ((mutated, cc), (plain, cc[:-1])):
            objects[source] = os.path.join(out, '%s%s.o' % (
                source, '' if flags is cc else '.plain'))
            subprocess.check_call(flags + ['-c', os.path.join(R300, source),
                                           '-o', objects[source]])
    programs = []
    for name in TESTS:
        programs.append(os.path.join(out, name))
        objects = [mutated[s] if s in TESTS_OF.get(name, SOURCES) else plain[s]
                   for s in SOURCES]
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
    if only and not any(name.endswith('.h') for name in only):
        programs = [p for p in programs
                    if os.path.basename(p) in TESTS]
    # A cache kept from an earlier run of the same sources saves running
    # again what was killed then.
    cache = os.environ.get('MUTANTS_CACHE', os.path.join(out, 'cache'))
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
             '--cache-path', cache,
             '--reporters', 'SQLite', '--report-dir', out,
             '--report-name', 'mutants', program, *extra],
            cwd=os.path.join(ROOT, 'tests/r300'), stdout=subprocess.DEVNULL)
    sys.exit(score(os.path.join(out, 'mutants.sqlite')))


def excuses():
    """tests/mutants-excused.txt: survivors that no test can or need catch"""
    found = {}
    with open(EXCUSED) as f:
        for line in f:
            if not line.strip() or line.startswith('#'):
                continue
            name, mutator, column, text, reason = line.rstrip('\n').split('\t')
            found[name, mutator, int(column), text] = reason
    return found


def score(database):
    """Each file needs MIN % of its mutants caught, the excused ones apart"""
    status = {}
    rows = sqlite3.connect(database).execute(
        'SELECT filename, mutator, line_number, column_number, '
        'execution_status FROM mutant')
    for *mutant, result in rows:
        # 2: the program passed; anything else is a mutant noticed
        status[tuple(mutant)] = status.get(tuple(mutant), False) or result != 2
    excused, used, sources = excuses(), set(), {}
    counts, survivors = {}, []
    for (path, mutator, line, column), caught in sorted(status.items()):
        if path not in sources:
            with open(path) as f:
                sources[path] = f.read().split('\n')
        source = sources[path][line - 1]
        # the column counts from the first character of the line
        key = (os.path.basename(path), mutator,
               column - (len(source) - len(source.lstrip())), source.strip())
        count = counts.setdefault(os.path.relpath(path, ROOT), [0, 0, 0])
        if caught:
            count[0] += 1
        elif key in excused:
            count[2] += 1
            used.add(key)
        else:
            count[1] += 1
            survivors.append('%s\t%s\t%d\t%s' % key +
                             '\t(line %d)' % line)
    failed = not counts
    print('\n'.join(survivors))
    for path, (caught, alive, apart) in sorted(counts.items()):
        percent = 100 * caught // (caught + alive) if caught + alive else 100
        failed |= percent < MIN
        print('%s: %d%% caught (%d, %d survive, %d excused)' %
              (path, percent, caught, alive, apart))
    for key in sorted(set(excused) - used):
        if any(os.path.basename(path) == key[0] for path in sources):
            print('excused but not a survivor: %s\t%s\t%d\t%s' % key)
    return int(failed)


if __name__ == '__main__':
    main()
