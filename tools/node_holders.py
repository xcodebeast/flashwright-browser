#!/usr/bin/env python3
"""Every field of long-lived state that can hold the number of a DOM node is known to what uses those numbers again.

The numbers of removed nodes go to new ones (pkg/engine/web/node_reuse.blood). A field that still has one and wasn't asked then
means another node. This looks at all fields that can be reached from a page or a client's session and whose type may hold
one. Each has to stand in node_holders.txt: in its first part if node_holders.blood and its kind ask it, else in the second.

node_holders.py          fails on fields that aren't there
node_holders.py list     prints those, as lines for it
"""
import collections, glob, os, re, sys

os.chdir(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
ROOTS = ['Page', 'Host', 'Runtime', 'Cdp']
NODE = re.compile(r'NodeId')
# A bare number is a node's only in the packages that have to do with them.
NUMBER = re.compile(r'\b(?:Map|Set)<\(?u(?:32|64)\b|Vec<\(?u32\b')
CLOSE = ('dom/', 'css/', 'layout/', 'paint/', 'engine/web/', 'app/')


def plain(source):
    return re.sub(r'//[^\n]*', '', re.sub(r'"(?:\\.|[^"\\\n])*"', '""', source))


def parts(body):
    """The fields or variants: what commas and line ends separate outside of all brackets."""
    out, depth, now = [], 0, ''
    for c in body:
        depth += (c in '(<[{') - (c in ')>]}')
        if depth == 0 and c in ',\n': out.append(now); now = ''
        else: now += c
    return [x.strip() for x in out + [now] if x.strip()]


def without_default(kind):
    depth = 0
    for i, c in enumerate(kind):
        depth += (c in '(<[') - (c in ')]' or c == '>' and kind[i - 1] != '-')
        if c == '=' and depth == 0: return kind[:i]
    return kind


types = collections.defaultdict(list)
for path in sorted(glob.glob('pkg/**/*.blood', recursive=True)):
    if path.endswith('_tests.blood'): continue
    source = plain(open(path).read())
    for m in re.finditer(r'(?m)^(?:pub |priv )?(?:linear |shareable )*(struct|enum) ([\w.]+)(?:<[^>{]*>)?[^{\n]*\{', source):
        end, depth = m.end(), 1
        while depth and end < len(source): depth += {'{': 1, '}': -1}.get(source[end], 0); end += 1
        fields = []
        for part in parts(source[m.end():end - 1]):
            if m[1] == 'struct':
                f = re.match(r'(?:pub |priv )*(\w+)\s*:\s*(.*)', re.sub(r'@\w+(\([^)]*\))?\s*', '', part), re.S)
                if f: fields.append((f[1], without_default(f[2])))
            else:
                f = re.match(r'(\w+)\s*(.+)', part, re.S)
                if f: fields.append((f[1], f[2]))
        types[m[2].split('.')[-1]].append((path[4:-6], fields))

found, seen, todo = {}, set(), list(ROOTS)
while todo:
    name = todo.pop()
    if name in seen: continue
    seen.add(name)
    for path, fields in types[name]:
        for field, kind in fields:
            kind = ' '.join(kind.split())
            if NODE.search(kind) or path.startswith(CLOSE) and NUMBER.search(kind): found[f'{path} {name}.{field}'] = kind
            todo += [w for w in re.findall(r'\b[A-Z]\w*', kind) if w in types]

listed = {line.strip() for line in open('tools/node_holders.txt') if line.strip() and line[0] != '#'}
new, gone = sorted(set(found) - listed), sorted(listed - set(found))
if sys.argv[1:] == ['list']:
    for name in new: print(name)
    sys.exit()
for name in new: print(f'{name}: {found[name]}\n  Can it hold a node for longer than a task? Then ask it in pkg/engine/web/node_holders.blood. Note it in tools/node_holders.txt')
for name in gone: print(f'{name} is in tools/node_holders.txt, but there is no such field any more')
print(f'{len(seen)} types, {len(found)} fields, {len(new)} unknown')
sys.exit(bool(new or gone))
