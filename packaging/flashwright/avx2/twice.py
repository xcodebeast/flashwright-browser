#!/usr/bin/env python3
"""twice.py IN.ll OUT.ll: puts the functions of functions.txt into the program twice, as they are and for processors with AVX2.

The program for x64 runs on every such processor. Its slowest loops take up to 1.7 times as long without AVX2, so the function that
others call only asks the processor, once per process, and goes on to one of the two. Blood hands Clang text, and this works on that text:
no source changes, and it reaches the packages and the library that come with Blood. Exits with 3 when there is nothing to do.

A function for AVX2 passes a vector of 32 bytes in one register, and one for every processor in two. So a function that gets one from a
function that is there twice is there twice as well, and a listed function may not get one itself.
"""
import fnmatch
import os
import re
import sys

NAME = r'@([\w$.]+|"[^"]+")'
WIDE = re.compile(r'<(\d+) x (i\d+|half|float|double|ptr)>')
BITS = {'half': 16, 'float': 32, 'double': 64, 'ptr': 64}
CALL = re.compile(r'\bcall\b[^@"]*' + NAME + r'\(')
SMALL = 150 # Lines of a function that the compiler may put in place of a call.
OLD_CPU = '"target-cpu"="x86-64"'
PROBE = '''
@__fw_avx2 = linkonce_odr hidden global i8 0, comdat, align 1
$__fw_avx2 = comdat any
$__fw_avx2_ask = comdat any
define internal fastcc i1 @__fw_has_avx2() alwaysinline nounwind "target-cpu"="x86-64" {
  %known = load atomic i8, ptr @__fw_avx2 monotonic, align 1
  %new = icmp eq i8 %known, 0
  br i1 %new, label %ask, label %done
ask:
  %found = call i8 @__fw_avx2_ask()
  br label %done
done:
  %all = phi i8 [ %known, %0 ], [ %found, %ask ]
  %yes = icmp eq i8 %all, 2
  ret i1 %yes
}
; Everything Clang uses for x86-64-v3, and a system that keeps the wide registers. 1: no, 2: yes.
define linkonce_odr hidden i8 @__fw_avx2_ask() cold noinline nounwind "target-cpu"="x86-64" comdat {
  %max = call { i32, i32, i32, i32 } asm sideeffect "xchgq %rbx, ${1:q}\\0Acpuid\\0Axchgq %rbx, ${1:q}", "={ax},=&r,={cx},={dx},0,2,~{dirflag},~{fpsr},~{flags}"(i32 0, i32 0)
  %max.a = extractvalue { i32, i32, i32, i32 } %max, 0
  %enough = icmp uge i32 %max.a, 7
  br i1 %enough, label %one, label %no
one:
  %l1 = call { i32, i32, i32, i32 } asm sideeffect "xchgq %rbx, ${1:q}\\0Acpuid\\0Axchgq %rbx, ${1:q}", "={ax},=&r,={cx},={dx},0,2,~{dirflag},~{fpsr},~{flags}"(i32 1, i32 0)
  %l1.c = extractvalue { i32, i32, i32, i32 } %l1, 2
  ; FMA, MOVBE, POPCNT, OSXSAVE, AVX, F16C
  %m1 = and i32 %l1.c, 952111104
  %ok1 = icmp eq i32 %m1, 952111104
  br i1 %ok1, label %seven, label %no
seven:
  %l7 = call { i32, i32, i32, i32 } asm sideeffect "xchgq %rbx, ${1:q}\\0Acpuid\\0Axchgq %rbx, ${1:q}", "={ax},=&r,={cx},={dx},0,2,~{dirflag},~{fpsr},~{flags}"(i32 7, i32 0)
  %l7.b = extractvalue { i32, i32, i32, i32 } %l7, 1
  ; BMI1, AVX2, BMI2
  %m7 = and i32 %l7.b, 296
  %ok7 = icmp eq i32 %m7, 296
  br i1 %ok7, label %more, label %no
more:
  %lx = call { i32, i32, i32, i32 } asm sideeffect "xchgq %rbx, ${1:q}\\0Acpuid\\0Axchgq %rbx, ${1:q}", "={ax},=&r,={cx},={dx},0,2,~{dirflag},~{fpsr},~{flags}"(i32 -2147483647, i32 0)
  %lx.c = extractvalue { i32, i32, i32, i32 } %lx, 2
  ; LZCNT
  %mx = and i32 %lx.c, 32
  %okx = icmp ne i32 %mx, 0
  br i1 %okx, label %system, label %no
system:
  %xcr = call { i32, i32 } asm sideeffect "xgetbv", "={ax},={dx},{cx}"(i32 0)
  %xcr0 = extractvalue { i32, i32 } %xcr, 0
  %kept = and i32 %xcr0, 6
  %keeps = icmp eq i32 %kept, 6
  br i1 %keeps, label %yes, label %no
yes:
  store atomic i8 2, ptr @__fw_avx2 monotonic, align 1
  ret i8 2
no:
  store atomic i8 1, ptr @__fw_avx2 monotonic, align 1
  ret i8 1
}
'''


def wide(text):
    """Whether the text has a vector that only AVX2 keeps in one register."""
    return any(int(n) * (BITS.get(t) or int(t[1:])) > 128 for n, t in WIDE.findall(text))


def plain_name(symbol):
    """blood$image_image.idct$0123... is listed as image_image.idct, and so is every version of a generic function."""
    m = re.fullmatch(r'"?blood\$(.*?)(?:_[0-9a-f]{40,})?\$[0-9a-f]{32}"?', symbol)
    return m and m[1]


def closing(text, at):
    """The parenthesis that closes the one at `at`."""
    depth = 0
    for i in range(at, len(text)):
        depth += (text[i] == '(') - (text[i] == ')')
        if not depth:
            return i
    raise ValueError(text[:200])


class Function:
    def __init__(self, lines, start, end):
        self.start, self.end = start, end
        head = lines[start]
        m = re.search(NAME + r'\(', head)
        self.symbol = m[1]
        last = closing(head, m.end() - 1)
        before = head[len('define '):m.start()]
        k = re.match(r'((?:(?:internal|private|hidden|dso_local|linkonce_odr|weak_odr|weak|available_externally) )*)(.*)', before)
        self.linkage, self.gives = k[1], k[2]
        self.takes = head[m.end():last]
        self.traits = head[last + 1:].rstrip()[:-1].strip()
        self.body = lines[start + 1:end]
        self.signature_is_wide = wide(before + self.takes)

    def renamed(self, suffix):
        return f'"{self.symbol[1:-1]}{suffix}"' if self.symbol.startswith('"') else self.symbol + suffix


def small(f):
    """Whether the compiler is told to put it in place of a call, or may well do so."""
    return len(f.body) <= SMALL and bool(re.search(r'\b(inlinehint|alwaysinline)\b', f.traits))


def busy(f):
    """Whether it has a loop or works on vectors, and isn't one of the small ones that come along."""
    seen, last = {}, {}
    for i, line in enumerate(f.body):
        m = re.match(r'([\w.$-]+):', line)
        if m:
            seen[m[1]] = i
        for label in re.findall(r'label %([\w.$-]+)', line) if ' = phi ' not in line else []:
            last[label] = i
    loop = any(at <= last.get(label, -1) for label, at in seen.items())
    return (loop or re.search(r'<\d+ x ', '\n'.join(f.body))) and not small(f) and not re.search(r'\bcold\b', f.traits)


def calls(body):
    """What the lines call by name, and whether a vector of 32 bytes goes along. None: called through a pointer."""
    for line in body:
        m = CALL.search(line)
        if m:
            if not m[1].startswith('llvm.'):
                yield m[1], wide(line)
        elif re.search(r'\bcall\b', line) and ' asm ' not in line:
            yield None, wide(line)


def aligned(body, types):
    """A vector of 32 bytes that crosses two cache lines takes twice as long, and the stack is only aligned to 16 bytes."""
    slot = re.compile(r'( = alloca (?:\[2 x <\d+ x \w+>\]|\[32 x i8\]|\[16 x i16\]|\[8 x (?:i32|float)\]|(%[\w.]+))), align (?:1|2|4|8|16)$')
    return [slot.sub(lambda m: m[1] + ', align 32' if not m[2] or m[2] in types else m[0], l) for l in body]


def shuffles(body):
    """Without SSSE3 Blood looks up bytes with 16 comparisons (emit_lane_swizzle). LLVM doesn't see what they are for."""
    text = '\n'.join(body)
    for m in re.finditer(r'  %sw_l_(\d+)_0 = shufflevector (<(16|32) x i8>) (\S+), ', text):
        n, kind, width, table = m[1], m[2], m[3], m[4]
        index = re.search(rf'  %sw_c_{n}_0 = icmp eq {re.escape(kind)} (\S+), ', text)[1]
        ask = '@llvm.x86.ssse3.pshuf.b.128' if width == '16' else '@llvm.x86.avx2.pshuf.b'
        bias = '<' + ', '.join(['i8 112'] * int(width)) + '>'
        text, done = re.subn(rf'  %sw_a_{n}_15 = or .*', lambda _: (
            f'  %sw_fw_{n} = call {kind} @llvm.uadd.sat.v{width}i8({kind} {index}, {kind} {bias})\n'
            f'  %sw_a_{n}_15 = call {kind} {ask}({kind} {table}, {kind} %sw_fw_{n})'), text)
        assert done == 1, f'swizzle {n}'
    return text.split('\n')


def twice(text, listed):
    """The text with the functions that `listed` says, or None."""
    lines = text.split('\n')
    functions, start = {}, None
    for i, line in enumerate(lines):
        if line.startswith('define '):
            start = i
        elif line == '}' and start is not None:
            f = Function(lines, start, i)
            functions[f.symbol] = f
            start = None
    groups = dict(re.findall(r'^attributes (#\d+) = \{(.*)\}$', text, re.M))
    wanted = [f for f in functions.values() if listed(plain_name(f.symbol) or '', f)]
    chosen, elsewhere, copies = {}, {}, {}

    def along(f, why=None):
        """The function with all functions here that it gives a vector of 32 bytes to, or why it can't be there twice."""
        found, todo = {}, [f]
        while todo and not why:
            g = todo.pop()
            if g.symbol in found:
                continue
            found[g.symbol] = g
            group = re.search(r'#\d+', g.traits)
            if not group or OLD_CPU not in groups.get(group[0], ''):
                why = f'{g.symbol} is for a processor of its own'
            for symbol, vector in calls(g.body):
                if vector and symbol in functions:
                    todo.append(functions[symbol])
                elif vector:
                    why = f'it passes a vector of 32 bytes to {symbol or "a pointer"}'
        return found, why

    for f in wanted:
        if 'available_externally' in f.linkage:
            elsewhere[f.symbol] = f
            continue
        found, why = along(f, 'it takes or gives a vector of 32 bytes' if f.signature_is_wide else None)
        if why:
            print(f'twice.py: {plain_name(f.symbol)} stays as it is: {why}', file=sys.stderr)
            if 'BLOOD_TWICE_LOG' in os.environ: # Temporary
                with open(os.environ['BLOOD_TWICE_LOG'], 'a') as log: print(plain_name(f.symbol), why, file=log)
            continue
        chosen[f.symbol] = f
        copies.update(found)
    if not chosen and not elsewhere:
        return None
    # The small functions they call come along, so that the compiler can put them in place as it does in a program that is only for AVX2.
    todo = list(copies.values())
    while todo:
        for symbol, _ in calls(todo.pop().body):
            g = functions.get(symbol)
            if g and symbol not in copies and (symbol in elsewhere or (len(g.body) <= SMALL or 'inline' in g.traits) and not re.search(r'\b(cold|noinline)\b', g.traits)):
                found, why = along(g)
                if not why:
                    todo += [h for s, h in found.items() if s not in copies]
                    copies.update(found)
    types = set(re.findall(r'^(%[\w.]+) = type .*\[2 x <\d+ x', text, re.M))
    free, used = max(int(g[1:]) for g in groups) + 1, {}

    def copy(f):
        """The function for AVX2. It calls the others for AVX2 without asking again."""
        body = [CALL.sub(lambda m: m[0].replace(m[1], copies[m[1]].renamed('.avx2')) if m[1] in copies else m[0], l) for l in aligned(shuffles(f.body), types)]
        group = re.search(r'#(\d+)', f.traits)[1]
        traits = re.sub(r'#\d+', f'#{used.setdefault(group, free + len(used))}', f.traits)
        traits = re.sub(r' ?\bcomdat\b(\([^)]*\))?', '', traits)
        return '\n'.join([f'define internal {f.gives}@{f.renamed(".avx2")}({f.takes}) {traits} {{', *body, '}'])

    out, at = [], 0
    for f in sorted([*chosen.values(), *elsewhere.values()], key=lambda f: f.start):
        out += lines[at:f.start]
        at = f.end + 1
        if f.symbol in elsewhere:
            # The copy from another file is only there to be inlined, which would bring back the slow one.
            traits = re.sub(r'\bcomdat\b|\balwaysinline\b', '', f.traits)
            out.append(f'declare {f.linkage.replace("available_externally ", "")}{f.gives}@{f.symbol}({f.takes}) {traits}')
            continue
        # It reads a byte of its own, whatever the function does with memory.
        traits = re.sub(r'\bmemory\((?:[^()]|\([^)]*\))*\)', '', f.traits)
        plain = re.sub(r' ?\bcomdat\b(\([^)]*\))?', '', f.traits)
        nothing = f.gives.strip().endswith('void')
        out += [f'define {f.linkage}{f.gives}@{f.symbol}({f.takes}) {traits} {{', '  %fw.has = call fastcc i1 @__fw_has_avx2()', '  br i1 %fw.has, label %fw.avx2, label %fw.plain']
        for kind in ['avx2', 'plain']:
            call = f'tail call {f.gives}@{f.renamed("." + kind)}({f.takes})'
            out += [f'fw.{kind}:', *([f'  {call}', '  ret void'] if nothing else [f'  %fw.{kind}.gives = {call}', f'  ret {returned(f.gives)} %fw.{kind}.gives'])]
        out += ['}', f'define internal {f.gives}@{f.renamed(".plain")}({f.takes}) {plain} {{', *f.body, '}']
    out += lines[at:]
    text = '\n'.join(out)
    if chosen:
        text += '\n' + '\n'.join(copy(f) for f in copies.values()) + PROBE
        for group, new in used.items():
            text += f'attributes #{new} = {{{groups["#" + group].replace(OLD_CPU, OLD_CPU[:-1] + "-v3" + chr(34))}}}\n'
        for ask, kind in [('@llvm.x86.ssse3.pshuf.b.128', '<16 x i8>'), ('@llvm.x86.avx2.pshuf.b', '<32 x i8>'), ('@llvm.uadd.sat.v16i8', '<16 x i8>'), ('@llvm.uadd.sat.v32i8', '<32 x i8>')]:
            if ask + '(' in text and not re.search('^declare .*' + re.escape(ask) + r'\(', text, re.M):
                text += f'declare {kind} {ask}({kind}, {kind})\n'
    return text


def returned(gives):
    """The type without `fastcc` and what is known about the value."""
    return re.sub(r'^(?:fastcc |ccc |(?:noundef|nonnull|noalias|zeroext|signext|inreg) |(?:align|dereferenceable|dereferenceable_or_null|range|nofpclass)\S*(?:\([^)]*\))? ?(?:\d+ )?)*', '', gives.strip())


if __name__ == '__main__':
    with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'functions.txt')) as f:
        names = {l.strip() for l in f if l.strip() and not l.startswith('#')}
    many = re.compile('|'.join(fnmatch.translate(n) for n in names if '*' in n))
    with open(sys.argv[1]) as f:
        made = twice(f.read(), lambda name, function: name in names or many.fullmatch(name) and busy(function))
    if made is None:
        sys.exit(3)
    with open(sys.argv[2], 'w') as f:
        f.write(made)
