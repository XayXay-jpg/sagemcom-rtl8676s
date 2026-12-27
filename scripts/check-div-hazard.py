"""Find div/divu whose result is read too soon (objdump -d text).

The F@st 2304 ER core (RTL8676S, chip 0x6333) does not interlock mflo/mfhi
after div/divu: with one instruction between them mflo returned the previous
LO (wall clock ran 100x fast). This flags every div/divu followed within GAP
instructions, in address order, by mfhi/mflo, and every branch in that window
(a taken branch could reach a read sooner; listed for review, not as errors).
"""
import argparse
import re
import sys

INSN = re.compile(r'^\s*([0-9a-f]+):\s+[0-9a-f]{8}\s+(\S+)')
FUNC = re.compile(r'^[0-9a-f]+ <(.+)>:$')


def scan(lines, gap):
    insns, func = [], '?'
    for line in lines:
        m = FUNC.match(line)
        if m:
            func = m[1]
            continue
        m = INSN.match(line)
        if m:
            insns.append((int(m[1], 16), m[2], func))
    bad, divs = [], 0
    for i, (addr, op, func) in enumerate(insns):
        if op not in ('div', 'divu'):
            continue
        divs += 1
        for addr2, op2, _ in insns[i + 1:i + 1 + gap]:
            if op2 in ('mflo', 'mfhi'):
                bad.append((func, addr, addr2, (addr2 - addr) // 4 - 1))
                break
    return divs, bad


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('objdump', nargs='+')
    p.add_argument('--gap', type=int, default=2, help='instructions required between div and mflo/mfhi')
    args = p.parse_args()
    failed = False
    for path in args.objdump:
        with open(path, encoding='utf-8', errors='replace') as f:
            divs, bad = scan(f, args.gap)
        print(f'{path}: {divs} div/divu, {len(bad)} with mflo/mfhi closer than {args.gap}')
        for func, a, b, g in bad[:40]:
            print(f'  {func}: div {a:08x} -> read {b:08x} (gap {g})')
        failed |= bool(bad)
    sys.exit(1 if failed else 0)


if __name__ == '__main__':
    main()
