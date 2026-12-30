"""Compares our light fitting of glyph heights (-x: places across, -f: the full fitting of web fonts) with FreeType's. fit.py [-x] [-f] PROBE FONT SIZE... → the glyphs that differ, per size."""
import ctypes, subprocess, sys
from ctypes import POINTER, byref, c_char_p, c_int, c_long, c_short, c_ubyte, c_uint, c_ushort, c_void_p
ft = ctypes.CDLL('libfreetype.so.6')
class Vector(ctypes.Structure): _fields_ = [('x', c_long), ('y', c_long)]
class Outline(ctypes.Structure): _fields_ = [('n_contours', c_ushort), ('n_points', c_ushort), ('points', POINTER(Vector)), ('tags', POINTER(c_ubyte)), ('contours', POINTER(c_ushort)), ('flags', c_int)]
class Box(ctypes.Structure): _fields_ = [(k, c_long) for k in ('a', 'b', 'c', 'd')]
class Generic(ctypes.Structure): _fields_ = [('data', c_void_p), ('fin', c_void_p)]
class Metrics(ctypes.Structure): _fields_ = [(k, c_long) for k in ('w', 'h', 'hbx', 'hby', 'ha', 'vbx', 'vby', 'va')]
class Bitmap(ctypes.Structure): _fields_ = [('rows', c_uint), ('width', c_uint), ('pitch', c_int), ('buffer', c_void_p), ('grays', c_ushort), ('mode', c_ubyte), ('pal', c_ubyte), ('palette', c_void_p)]
class Slot(ctypes.Structure): _fields_ = [('library', c_void_p), ('face', c_void_p), ('next', c_void_p), ('index', c_uint), ('generic', Generic), ('metrics', Metrics), ('lha', c_long), ('lva', c_long), ('advance', Vector), ('format', c_int), ('bitmap', Bitmap), ('left', c_int), ('top', c_int), ('outline', Outline)]
class Face(ctypes.Structure): _fields_ = [('num_faces', c_long), ('face_index', c_long), ('flags', c_long), ('style', c_long), ('num_glyphs', c_long), ('family', c_char_p), ('sname', c_char_p), ('nfix', c_int), ('sizes', c_void_p), ('ncm', c_int), ('cms', c_void_p), ('generic', Generic), ('bbox', Box), ('upem', c_ushort), ('asc', c_short), ('desc', c_short), ('height', c_short), ('maw', c_short), ('mah', c_short), ('up', c_short), ('ut', c_short), ('glyph', POINTER(Slot))]
HOW = 1 << 16
WAY = 'x' if sys.argv[1] == '-x' else 'y'
if WAY == 'x': del sys.argv[1]
FULL = sys.argv[1] == '-f'
if FULL: del sys.argv[1]; HOW = 1 << 5
def heights(o):
    out, first = [], 0
    for k in range(o.n_contours):
        last = o.contours[k]
        ys = [(getattr(o.points[i], WAY), o.tags[i] & 1) for i in range(first, last + 1)]; first = last + 1
        if len(ys) < 2: continue
        s = next((i for i, p in enumerate(ys) if p[1]), None)
        start = ys[s][0] if s is not None else (ys[0][0] + ys[-1][0]) / 2
        ring = ys[s + 1:] + ys[:s] if s is not None else ys
        out.append(start); held = None
        for y, on in ring:
            if on: out += [held, y] if held is not None else [y]; held = None
            else:
                if held is not None: out += [held, (held + y) / 2]
                held = y
        if held is not None: out += [held, start]
    return out
lib, face = c_void_p(), POINTER(Face)()
probe, font, *sizes = sys.argv[1:]
assert not ft.FT_Init_FreeType(byref(lib)) and not ft.FT_New_Face(lib, font.encode(), c_long(0), byref(face))
ours = {}
for line in subprocess.run([probe, ('full-' if FULL else '') + ('outlines' if WAY == 'y' else 'sideways'), font, *sizes], capture_output=True, text=True).stdout.splitlines():
    s, g, *ys = line.split(); ours[s, int(g)] = [int(y) for y in ys]
ft.FT_Get_Char_Index.argtypes = [c_void_p, ctypes.c_ulong]
char = {}
for c in range(0x20, 0x2C00): char.setdefault(ft.FT_Get_Char_Index(face, c), chr(c))
for s in sizes:
    ft.FT_Set_Char_Size(face, c_long(round(float(s) * 64)), c_long(round(float(s) * 64)), 72, 72)
    bad, total = [], 0
    for g in range(min(face.contents.num_glyphs, 3000)):
        if (s, g) not in ours or ft.FT_Load_Glyph(face, g, HOW): continue
        total += 1
        a, b = heights(face.contents.glyph.contents.outline), ours[s, g]
        off = max((abs(x - y) for x, y in zip(a, b)), default=0) if len(a) == len(b) else 999
        if off > 1: bad.append((char.get(g, f'#{g}'), round(off)))
    print(f'{s}: {len(bad)} of {total} differ', ' '.join(f'{c}{o}' for c, o in bad[:3000]))
