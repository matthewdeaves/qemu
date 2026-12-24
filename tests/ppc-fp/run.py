#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Build fp_test.c, run it twice on a bare mac99, compare.

usage: run.py [--bench] [path/to/qemu-system-ppc]

The first run uses the host FP fast path, the second PPC_STRICT_FP=1
(softfloat).  Result and FPSCR of every case must be the same.  lfs/stfs and
lmw/stmw are checked by the guest itself.  --bench runs the image once and
only prints the times.

The program runs from RAM (too big for the firmware window, where the NVRAM
sits at 0xfff04000): -device loader puts it there and a three instruction
firmware jumps to it.

Like tests/ppc-vmx/run.py and the other bare-metal checks in this tree, this is
a script run by hand or by CI, not a meson test: it needs a PowerPC cross
compiler.  Needs clang with the PowerPC target, ld.lld and llvm-objcopy.
"""
import importlib.util
import os
import re
import struct
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
VMX = os.path.join(HERE, '..', 'ppc-vmx')

spec = importlib.util.spec_from_file_location('vmxrun',
                                              os.path.join(VMX, 'run.py'))
vmx = importlib.util.module_from_spec(spec)
spec.loader.exec_module(vmx)

ARGS = [a for a in sys.argv[1:] if a != '--bench']
BENCH_ONLY = '--bench' in sys.argv[1:]
QEMU = (ARGS[0] if ARGS else
        os.path.join(HERE, '..', '..', 'build', 'qemu-system-ppc'))
STATUS = 0x10000
BENCH = 0x10100
RECORDS = 0x1000000
CASES = 40000
SEQ = 0x2000000
STEPS = 400000
OPS = ('fadd fadds fsub fsubs fmul fmuls fdiv fdivs fmadd fmadds fmsub '
       'fmsubs fnmadd fnmadds fnmsub fnmsubs').split()
BENCHES = ['fmadd/fmadds/fadd loop', 'lfs/stfs loop', 'lmw/stmw of 18']
SIZE = CASES * 2 * len(OPS) * 12


def build(out):
    cc = [vmx.tool('clang'), '--target=powerpc-unknown-none-elf',
          '-mcpu=7450', '-O2', '-ffreestanding', '-fno-builtin', '-nostdlib',
          '-fno-pic', '-c']
    objs = []
    for src in (os.path.join(VMX, 'start.S'), os.path.join(HERE, 'regs.S'),
                os.path.join(HERE, 'fp_test.c')):
        obj = os.path.join(out, os.path.basename(src) + '.o')
        subprocess.check_call(cc + [src, '-o', obj])
        objs.append(obj)
    elf = os.path.join(out, 'fp_test.elf')
    subprocess.check_call([vmx.tool('ld.lld'), '-T',
                           os.path.join(HERE, 'link.ld'), '-o', elf] + objs)
    # reset enters at 0xfff00100: lis r3,0x10; mtctr r3; bctr
    with open(os.path.join(out, 'jump.bin'), 'wb') as f:
        f.write(bytes(0x100) +
                struct.pack('>III', 0x3c600010, 0x7c6903a6, 0x4e800420))
    return elf


def run_image(img, out, strict):
    """Run the image; return (status, bench ticks, records, sequences, FPSCR
    as the monitor shows it)."""
    sock = os.path.join(out, 'mon.sock')
    dump = os.path.join(out, 'records.bin')
    if os.path.exists(sock):
        os.unlink(sock)
    env = dict(os.environ, PPC_STRICT_FP='1' if strict else '0')
    q = subprocess.Popen([QEMU, '-M', 'mac99', '-cpu', '7450', '-m', '128',
                          '-bios', os.path.join(out, 'jump.bin'),
                          '-device', f'loader,file={img}',
                          '-display', 'none', '-serial', 'none',
                          '-audio', 'none',
                          '-monitor', f'unix:{sock},server=on,wait=off'],
                         stdout=subprocess.DEVNULL, env=env)
    try:
        mon = vmx.Monitor(sock)
        for _ in range(2400):
            if mon.words(STATUS, 1) == [0x46505431]:
                break
            time.sleep(0.25)
        else:
            sys.exit('test did not finish')
        status = mon.words(STATUS, 5)
        ticks = mon.words(BENCH, len(BENCHES))
        mon.cmd(f'pmemsave {RECORDS:#x} {SIZE:#x} "{dump}"')
        with open(dump, 'rb') as f:
            records = f.read()
        mon.cmd(f'pmemsave {SEQ:#x} {STEPS * 12:#x} "{dump}"')
        with open(dump, 'rb') as f:
            sequences = f.read()
        fpscr = re.search(r'FPSCR ([0-9a-f]+)', mon.cmd('info registers'))
        return status, ticks, records, sequences, fpscr.group(1)
    finally:
        q.kill()
        q.wait()


def compare(fast, strict):
    """Count the cases whose result or FPSCR differ, and show the first."""
    total = 0
    count = dict.fromkeys(OPS, 0)
    bits = dict.fromkeys(OPS, 0)
    for off in range(0, SIZE, 12):
        a, b = fast[off:off + 12], strict[off:off + 12]
        if a == b:
            continue
        index = off // 12
        op = OPS[index % len(OPS)]
        fa, sa = struct.unpack('>III', a), struct.unpack('>III', b)
        if not count[op]:
            print(f'DIFF {op} case {index // 32} state {index // 16 % 2}: '
                  f'fast {fa[0]:08x}{fa[1]:08x} fpscr {fa[2]:08x}, '
                  f'softfloat {sa[0]:08x}{sa[1]:08x} fpscr {sa[2]:08x}')
        count[op] += 1
        bits[op] |= fa[2] ^ sa[2]
        total += 1
    for op in OPS:
        if count[op]:
            print(f'FAIL {op}: {count[op]} of {CASES * 2} differ, '
                  f'FPSCR bits {bits[op]:08x}')
    return total


def compare_sequences(fast, strict):
    """Count the steps of the random sequences that differ; show the first."""
    differ = [off for off in range(0, STEPS * 12, 12)
              if fast[off:off + 12] != strict[off:off + 12]]
    if differ:
        off = differ[0]
        print(f'FAIL sequences: first difference at step {off // 12}: fast '
              f'{fast[off:off + 12].hex(" ", 4)}, softfloat '
              f'{strict[off:off + 12].hex(" ", 4)}')
    return len(differ)


def main():
    with tempfile.TemporaryDirectory(prefix='ppc-fp-') as out:
        img = build(out)
        status, ticks, fast, seq, fpscr = run_image(img, out, False)
        for name, t in zip(BENCHES, ticks):
            print(f'bench {name:28s} {t / 25_000:8.1f} ms')  # 25 MHz timebase
        if BENCH_ONLY:
            return 0
        strict_status, _, strict, strict_seq, strict_fpscr = run_image(
            img, out, True)
    fails = 0
    for i, name in enumerate(('lfs', 'stfs', 'lmw', 'stmw'), 1):
        for run, words in (('fast', status), ('strict', strict_status)):
            if words[i]:
                print(f'FAIL {name} ({run} run): {words[i]} mismatches')
                fails += words[i]
    if len(fast) != SIZE or len(strict) != SIZE:
        sys.exit('short memory dump')
    differ = compare(fast, strict)
    if len(seq) != STEPS * 12 or len(strict_seq) != STEPS * 12:
        sys.exit('short memory dump')
    seq_differ = compare_sequences(seq, strict_seq)
    print(f'{STEPS} sequence steps, {seq_differ} differ from softfloat')
    if fpscr != strict_fpscr:
        print(f'FAIL monitor: FPSCR {fpscr}, softfloat {strict_fpscr}')
    print(f'{SIZE // 12} arithmetic cases, {differ} differ from softfloat; '
          f'{fails} load/store failures')
    return 1 if differ or seq_differ or fails or fpscr != strict_fpscr else 0


if __name__ == '__main__':
    sys.exit(main())
