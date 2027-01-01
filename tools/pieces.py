#!/usr/bin/env python3
"""pieces.py CLANG: compiles tools/pieces.c for x64 and arm64 and writes its machine code down in pieces.h, pieces_x64.h and pieces_a64.h.

CLANG is clang 19 or newer, which knows `preserve_none`: `zig clang` of zig 0.17.1 made the files in the repository. Run this after every change of pieces.c, values.h
or quick.h. The same compiler makes the same files, so a build needs none."""
import pathlib, struct, subprocess, sys, tempfile
C = pathlib.Path(__file__).resolve().parent.parent / 'pkg/loops/c'
FLAGS = '-ffreestanding -nostdlibinc -std=gnu11 -O2 -fno-pic -fno-pie -fomit-frame-pointer -fno-asynchronous-unwind-tables -fno-stack-protector -fno-jump-tables -ffunction-sections -Wall -Wno-gnu -Wno-uninitialized -Xclang -no-enable-noundef-analysis'.split()
HOLES = ['a', 'b', 'c', 'n', 'm', 'hi', 'lo']
WAYS = ['next', 'target', 'other', 'leave', 'do_call', 'do_tail', 'do_new', 'do_ret']
# How a hole is filled: 32 bits; 32 bits that the processor takes as signed; what a jump has to add; the two halves on arm64, and its jump.
HOW = {(62, 10): 'H_WORD', (62, 11): 'H_SIGNED', (62, 4): 'H_JUMP', (62, 2): 'H_JUMP', (183, 275): 'H_LOW', (183, 277): 'H_HIGH', (183, 282): 'H_JUMP'}

def read(obj):
    """The pieces of an object file: name, code, holes."""
    b = obj.read_bytes(); machine, = struct.unpack_from('<H', b, 18); shoff, = struct.unpack_from('<Q', b, 40); shnum, shstr = struct.unpack_from('<HH', b, 60)
    heads = [struct.unpack_from('<IIQQQQIIQQ', b, shoff + 64 * i) for i in range(shnum)]
    text = lambda t, at: b[heads[t][4] + at:b.index(0, heads[t][4] + at)].decode()
    names = [text(shstr, h[0]) for h in heads]; symtab = next(i for i, h in enumerate(heads) if h[1] == 2); strs = heads[symtab][6]
    symbols = [struct.unpack_from('<IBBHQQ', b, heads[symtab][4] + 24 * i) for i in range(heads[symtab][5] // 24)]
    pieces = {}
    for i, h in enumerate(heads):
        if names[i].startswith('.text.p_'): pieces[i] = [names[i][8:], bytearray(b[h[4]:h[4] + h[5]]), []]
        elif h[2] & 2 and h[5] and names[i] not in ('.text',): raise SystemExit(f'{obj.name}: {names[i]}: a piece may not have data of its own')
    for h in heads:
        if h[1] != 4 or h[7] not in pieces: continue
        name, code, holes = pieces[h[7]]
        for k in range(h[5] // 24):
            at, info, add = struct.unpack_from('<QQq', b, h[4] + 24 * k); symbol = text(strs, symbols[info >> 32][0]); how = HOW.get((machine, info & 0xffffffff))
            if how is None: raise SystemExit(f'{name}: relocation {info & 0xffffffff} of {symbol}')
            if symbol.startswith('hole_'): what = HOLES.index(symbol[5:])
            elif symbol in WAYS: what = len(HOLES) + WAYS.index(symbol)
            else: raise SystemExit(f'{name} calls {symbol}')
            if how == 'H_JUMP' and machine == 62: add += 4
            if how == 'H_JUMP' and add: raise SystemExit(f'{name}: {symbol} + {add}')
            holes.append((at, what, how, add))
        if machine == 183: arm(name, code, holes)
        # The last jump to what follows anyway.
        if holes and max(holes)[1] == len(HOLES) and max(holes)[2] == 'H_JUMP' and max(holes)[0] == len(code) - 4 and (machine == 183 or code[-5] == 0xe9):
            holes.remove(max(holes)); del code[-4 if machine == 183 else -5:]
    return list(pieces.values())

def arm(name, code, holes):
    """`adrp` and `add` make an address. A number needs `movz` and `movk` instead."""
    for at, _, how, _ in holes:
        if how not in ('H_LOW', 'H_HIGH'): continue
        i, = struct.unpack_from('<I', code, at); rd, rn = i & 31, i >> 5 & 31
        if how == 'H_LOW': new = 0xd2800000 | rd
        else:
            if rd != rn or i >> 22 != 0x244: raise SystemExit(f'{name}: an address is put together in another way')
            new = 0xf2a00000 | rd
        struct.pack_into('<I', code, at, new)

def write(to, pieces):
    out, all_holes, rows, at = [], [], [], 0
    for name, code, holes in pieces:
        rows.append(f'{{{at}, {len(code)}, {len(all_holes)}, {len(holes)}}}'); all_holes += [f'{{{a}, {w}, {h}, {p}}}' for a, w, h, p in sorted(holes)]; out += code; at += len(code)
    lines = lambda items, n: ',\n'.join(', '.join(items[i:i + n]) for i in range(0, len(items), n))
    to.write_text(f'/* Made by tools/pieces.py from pieces.c. */\nstatic const uint8_t piece_code[] = {{\n{lines([str(x) for x in out], 48)}}};\nstatic const Hole piece_holes[] = {{\n{lines(all_holes, 12)}}};\n'
        f'static const Piece pieces[] = {{\n{lines(rows, 10)}}};\n'); return at

with tempfile.TemporaryDirectory() as d:
    made = []
    for cpu, to in [('x86_64', 'pieces_x64.h'), ('aarch64', 'pieces_a64.h')]:
        obj = pathlib.Path(d) / (cpu + '.o'); more = ['-ffixed-x18'] if cpu == 'aarch64' else []
        subprocess.run([*sys.argv[1:], f'--target={cpu}-linux-gnu', *FLAGS, *more, '-c', f'-I{C}', str(pathlib.Path(__file__).with_suffix('.c')), '-o', str(obj)], check=True); made.append(read(obj)); print(to, len(made[-1]), 'pieces,', write(C / to, made[-1]), 'bytes')
    names = [p[0] for p in made[0]]
    if names != [p[0] for p in made[1]]: raise SystemExit('the processors have different pieces')
    (C / 'pieces.h').write_text('/* Made by tools/pieces.py from pieces.c. */\n#pragma once\n#include <stdint.h>\nenum { ' + ', '.join('P_' + n for n in names) + ' };\n'
        'enum { ' + ', '.join('W_' + w for w in HOLES + WAYS) + ', W_ALL };\nenum { H_WORD, H_SIGNED, H_JUMP, H_LOW, H_HIGH };\n'
        'typedef struct { uint16_t at; uint8_t what, how; int32_t plus; } Hole;\ntypedef struct { uint32_t at; uint16_t size, holes, n; } Piece;\n')
