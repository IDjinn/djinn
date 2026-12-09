"""Converts directories of SVG icons into the compact text pack read by std::graphics::IconPack.

One icon per line, tab separated:  name  viewBox("x y w h")  stroke_width  layers
A layer is  <F|S><color>:<path data>,  layers are joined by '|'.  color is '-' (tinted by the text color) or
rrggbb / rrggbbaa.  'F' fills, 'S' strokes (round caps and joins, width stroke_width in viewBox units).
Numbers are rounded to two decimals.  Elements that use clip paths, masks or gradients are not representable:
the icon is skipped (the count is printed).
"""
import math, os, re, sys
import xml.etree.ElementTree as ET

NUM = re.compile(r'[-+]?(?:\d*\.\d+|\d+\.?)(?:[eE][-+]?\d+)?')


def fmt(value):
    text = ('%.2f' % value).rstrip('0').rstrip('.')
    if text in ('-0', ''):
        text = '0'
    if text.startswith('0.'):
        text = text[1:]
    elif text.startswith('-0.'):
        text = '-' + text[2:]
    return text


def shrink(d):
    # the first operand after a letter needs no space, a negative number or a '.' number ends the previous one
    d = NUM.sub(lambda m: fmt(float(m.group())), d)
    d = re.sub(r'[\s,]+', ' ', d.strip())
    d = re.sub(r' ?([a-zA-Z]) ?', r'\1', d)
    d = re.sub(r' (?=-)', '', d)
    d = re.sub(r'(\.\d+) (?=\.)', r'\1', d)
    return d


def tokens(d):
    for m in re.finditer(r'([a-zA-Z])|([-+]?(?:\d*\.\d+|\d+\.?)(?:[eE][-+]?\d+)?)', d):
        yield m.group(1) or float(m.group(2))


def arc_to_cubics(x1, y1, rx, ry, phi, fa, fs, x2, y2):
    if rx == 0 or ry == 0:
        return [('L', x2, y2)]
    rx, ry = abs(rx), abs(ry)
    cp, sp = math.cos(phi), math.sin(phi)
    dx, dy = (x1 - x2) / 2, (y1 - y2) / 2
    x1p, y1p = cp * dx + sp * dy, -sp * dx + cp * dy
    lam = x1p ** 2 / rx ** 2 + y1p ** 2 / ry ** 2
    if lam > 1:
        s = math.sqrt(lam)
        rx, ry = rx * s, ry * s
    num = rx ** 2 * ry ** 2 - rx ** 2 * y1p ** 2 - ry ** 2 * x1p ** 2
    den = rx ** 2 * y1p ** 2 + ry ** 2 * x1p ** 2
    co = math.sqrt(max(0, num / den)) if den else 0
    if fa == fs:
        co = -co
    cxp, cyp = co * rx * y1p / ry, -co * ry * x1p / rx
    cx, cy = cp * cxp - sp * cyp + (x1 + x2) / 2, sp * cxp + cp * cyp + (y1 + y2) / 2

    def ang(ux, uy, vx, vy):
        a = math.atan2(ux * vy - uy * vx, ux * vx + uy * vy)
        return a
    t1 = ang(1, 0, (x1p - cxp) / rx, (y1p - cyp) / ry)
    dt = ang((x1p - cxp) / rx, (y1p - cyp) / ry, (-x1p - cxp) / rx, (-y1p - cyp) / ry)
    if not fs and dt > 0:
        dt -= 2 * math.pi
    elif fs and dt < 0:
        dt += 2 * math.pi
    n = max(1, int(math.ceil(abs(dt) / (math.pi / 2) - 1e-9)))
    out = []
    step = dt / n
    k = 4 / 3 * math.tan(step / 4)
    t = t1
    for _ in range(n):
        c1, s1 = math.cos(t), math.sin(t)
        c2, s2 = math.cos(t + step), math.sin(t + step)
        pts = [(c1 - k * s1, s1 + k * c1), (c2 + k * s2, s2 - k * c2), (c2, s2)]
        res = []
        for ux, uy in pts:
            ux, uy = ux * rx, uy * ry
            res.append((cp * ux - sp * uy + cx, sp * ux + cp * uy + cy))
        out.append(('C',) + tuple(v for p in res for v in p))
        t += step
    return out


def to_segments(d):
    """Absolute segments: ('M',x,y) ('L',x,y) ('C',x1,y1,x2,y2,x,y) ('Z',)."""
    toks = list(tokens(d))
    i = 0
    segs = []
    cmd = None
    x = y = sx = sy = 0.0
    lastc = None
    lastq = None

    def num():
        nonlocal i
        v = toks[i]
        i += 1
        return v
    while i < len(toks):
        if isinstance(toks[i], str):
            cmd = toks[i]
            i += 1
            if cmd in 'zZ':
                segs.append(('Z',))
                x, y = sx, sy
                lastc = lastq = None
                continue
        up = cmd.upper()
        rel = cmd.islower()
        ox, oy = (x, y) if rel else (0.0, 0.0)
        nc = nq = None
        if up == 'M':
            x, y = ox + num(), oy + num()
            sx, sy = x, y
            segs.append(('M', x, y))
            cmd = 'l' if rel else 'L'
        elif up == 'L':
            x, y = ox + num(), oy + num()
            segs.append(('L', x, y))
        elif up == 'H':
            x = (x if rel else 0) + num()
            segs.append(('L', x, y))
        elif up == 'V':
            y = (y if rel else 0) + num()
            segs.append(('L', x, y))
        elif up == 'C':
            a = [ox + num(), oy + num(), ox + num(), oy + num(), ox + num(), oy + num()]
            segs.append(('C',) + tuple(a))
            nc = (a[2], a[3])
            x, y = a[4], a[5]
        elif up == 'S':
            c1 = (2 * x - lastc[0], 2 * y - lastc[1]) if lastc else (x, y)
            a = [c1[0], c1[1], ox + num(), oy + num(), ox + num(), oy + num()]
            segs.append(('C',) + tuple(a))
            nc = (a[2], a[3])
            x, y = a[4], a[5]
        elif up in 'QT':
            if up == 'Q':
                q = (ox + num(), oy + num())
            else:
                q = (2 * x - lastq[0], 2 * y - lastq[1]) if lastq else (x, y)
            ex, ey = ox + num(), oy + num()
            segs.append(('C', x + 2 / 3 * (q[0] - x), y + 2 / 3 * (q[1] - y), ex + 2 / 3 * (q[0] - ex), ey + 2 / 3 * (q[1] - ey), ex, ey))
            nq = q
            x, y = ex, ey
        elif up == 'A':
            rx, ry, phi, fa, fs = num(), num(), math.radians(num()), num(), num()
            ex, ey = ox + num(), oy + num()
            for s in arc_to_cubics(x, y, rx, ry, phi, fa != 0, fs != 0, ex, ey):
                segs.append(s)
            x, y = ex, ey
        else:
            raise ValueError('path command ' + cmd)
        lastc, lastq = nc, nq
    return segs


def transform_segments(segs, m):
    a, b, c, d, e, f = m
    out = []
    for s in segs:
        if s[0] == 'Z':
            out.append(s)
            continue
        pts = s[1:]
        res = []
        for k in range(0, len(pts), 2):
            px, py = pts[k], pts[k + 1]
            res += [a * px + c * py + e, b * px + d * py + f]
        out.append((s[0],) + tuple(res))
    return out


def segments_to_d(segs):
    parts = []
    for s in segs:
        parts.append(s[0] + ' '.join(fmt(v) for v in s[1:]))
    return shrink(''.join(parts))


def parse_transform(text):
    m = (1.0, 0.0, 0.0, 1.0, 0.0, 0.0)

    def mul(p, q):
        return (p[0] * q[0] + p[2] * q[1], p[1] * q[0] + p[3] * q[1], p[0] * q[2] + p[2] * q[3], p[1] * q[2] + p[3] * q[3],
                p[0] * q[4] + p[2] * q[5] + p[4], p[1] * q[4] + p[3] * q[5] + p[5])
    for name, args in re.findall(r'(\w+)\s*\(([^)]*)\)', text or ''):
        v = [float(n) for n in NUM.findall(args)]
        if name == 'matrix':
            t = tuple(v)
        elif name == 'translate':
            t = (1, 0, 0, 1, v[0], v[1] if len(v) > 1 else 0)
        elif name == 'scale':
            t = (v[0], 0, 0, v[1] if len(v) > 1 else v[0], 0, 0)
        elif name == 'rotate':
            r = math.radians(v[0])
            t = (math.cos(r), math.sin(r), -math.sin(r), math.cos(r), 0, 0)
            if len(v) == 3:
                t = mul(mul((1, 0, 0, 1, v[1], v[2]), t), (1, 0, 0, 1, -v[1], -v[2]))
        else:
            raise ValueError('transform ' + name)
        m = mul(m, t)
    return m


def shape_to_d(tag, a):
    f = lambda k, default=0.0: float(NUM.match(a.get(k, str(default))).group()) if k in a or default is not None else 0.0
    if tag == 'path':
        return a['d']
    if tag == 'circle':
        cx, cy, r = f('cx'), f('cy'), f('r')
        return 'M%s %sa%s %s 0 1 0 %s 0a%s %s 0 1 0 %s 0z' % (fmt(cx - r), fmt(cy), fmt(r), fmt(r), fmt(2 * r), fmt(r), fmt(r), fmt(-2 * r))
    if tag == 'ellipse':
        cx, cy, rx, ry = f('cx'), f('cy'), f('rx'), f('ry')
        return 'M%s %sa%s %s 0 1 0 %s 0a%s %s 0 1 0 %s 0z' % (fmt(cx - rx), fmt(cy), fmt(rx), fmt(ry), fmt(2 * rx), fmt(rx), fmt(ry), fmt(-2 * rx))
    if tag == 'rect':
        x, y, w, h = f('x'), f('y'), f('width'), f('height')
        rx = f('rx') if 'rx' in a else (f('ry') if 'ry' in a else 0.0)
        ry = f('ry') if 'ry' in a else rx
        rx, ry = min(rx, w / 2), min(ry, h / 2)
        if rx == 0 and ry == 0:
            return 'M%s %sh%sv%sh%sz' % (fmt(x), fmt(y), fmt(w), fmt(h), fmt(-w))
        return ('M%s %sh%sa%s %s 0 0 1 %s %sv%sa%s %s 0 0 1 %s %sh%sa%s %s 0 0 1 %s %sv%sa%s %s 0 0 1 %s %sz' % (
            fmt(x + rx), fmt(y), fmt(w - 2 * rx), fmt(rx), fmt(ry), fmt(rx), fmt(ry), fmt(h - 2 * ry), fmt(rx), fmt(ry), fmt(-rx), fmt(ry),
            fmt(-(w - 2 * rx)), fmt(rx), fmt(ry), fmt(-rx), fmt(-ry), fmt(-(h - 2 * ry)), fmt(rx), fmt(ry), fmt(rx), fmt(-ry)))
    if tag == 'line':
        return 'M%s %sL%s %s' % (fmt(f('x1')), fmt(f('y1')), fmt(f('x2')), fmt(f('y2')))
    if tag in ('polyline', 'polygon'):
        v = [float(n) for n in NUM.findall(a['points'])]
        pts = ['%s %s' % (fmt(v[k]), fmt(v[k + 1])) for k in range(0, len(v) - 1, 2)]
        return 'M' + 'L'.join(pts) + ('z' if tag == 'polygon' else '')
    return None


def color_of(value, inherited):
    if value is None:
        return inherited
    return value


NAMED = {'green': '008000', 'navy': '000080', 'red': 'ff0000', 'white': 'ffffff', 'black': '000000', 'blue': '0000ff',
         'yellow': 'ffff00', 'orange': 'ffa500', 'gray': '808080', 'grey': '808080', 'purple': '800080', 'lime': '00ff00', 'azure': 'f0ffff'}


def hexcolor(value):
    value = value.strip()
    if value in NAMED:
        return NAMED[value]
    if value == 'currentColor' or value is None:
        return '-'
    if value.startswith('#'):
        h = value[1:].lower()
        if len(h) == 3:
            h = ''.join(c * 2 for c in h)
        return h
    raise ValueError('color ' + value)


SKIP = {'defs', 'clipPath', 'mask', 'linearGradient', 'radialGradient', 'title', 'desc', 'metadata'}


def convert(path, default_fill, default_stroke):
    root = ET.parse(path).getroot()
    q = lambda e: e.tag.split('}')[-1]
    vb = root.get('viewBox')
    if vb is None:
        vb = '0 0 %s %s' % (root.get('width', '24'), root.get('height', '24'))
    vb = ' '.join(fmt(float(n)) for n in NUM.findall(vb))
    layers = []
    sw = {'v': None}
    unsupported = [False]

    def walk(e, st):
        tag = q(e)
        if tag in SKIP:
            if tag in ('clipPath', 'mask', 'linearGradient', 'radialGradient'):
                pass
            return
        st = dict(st)
        for k in ('fill', 'stroke', 'stroke-width', 'opacity', 'fill-opacity', 'fill-rule'):
            if k in e.attrib:
                st[k] = e.get(k)
        if 'clip-path' in e.attrib or 'mask' in e.attrib or 'filter' in e.attrib or (e.get('fill') or '').startswith('url('):
            unsupported[0] = True
            return
        if 'transform' in e.attrib:
            st['transform'] = e.get('transform') if 'transform' not in st else st['transform'] + ' ' + e.get('transform')
        d = shape_to_d(tag, e.attrib)
        if d is not None:
            if 'transform' in st:
                m = parse_transform(st['transform'])
                d = segments_to_d(transform_segments(to_segments(d), m))
            d = shrink(d)
            fill = st.get('fill', 'currentColor')
            stroke = st.get('stroke', 'none')
            alpha = float(st.get('opacity', '1')) * float(st.get('fill-opacity', '1'))
            suffix = ''
            if alpha < 0.999:
                suffix = '%02x' % round(alpha * 255)
            evenodd = st.get('fill-rule') == 'evenodd'
            if stroke != 'none' and fill == 'none':
                layers.append(('S', hexcolor(stroke), d, evenodd))
                if st.get('stroke-width'):
                    sw['v'] = float(st['stroke-width'])
            elif fill != 'none':
                c = hexcolor(fill)
                if suffix:
                    c = (c if c != '-' else '000000') + suffix
                layers.append(('F', c, d, evenodd))
        for child in e:
            walk(child, st)
    base = {}
    if default_fill is not None:
        base['fill'] = default_fill
    if default_stroke is not None:
        base['stroke'] = default_stroke
    walk(root, base)
    if unsupported[0]:
        return None
    if sw['v'] is None:
        sw['v'] = float(root.get('stroke-width', '0') or 0)
    return vb, sw['v'], layers


def merge(layers):
    out = []
    for mode, color, d, eo in layers:
        if out and out[-1][0] == mode and out[-1][1] == color:
            prev = out[-1]
            joined = prev[2] + (d[0].upper() + d[1:] if d[:1] == 'm' else d)
            out[-1] = (mode, color, joined, prev[3] or eo)
        else:
            out.append((mode, color, d, eo))
    return out


def pack(directory, names=None, default_fill=None, default_stroke=None, suffix=''):
    lines = []
    skipped = 0
    for file in sorted(os.listdir(directory)):
        if not file.endswith('.svg'):
            continue
        name = file[:-4]
        if names and not names(name):
            continue
        try:
            result = convert(os.path.join(directory, file), default_fill, default_stroke)
        except Exception as error:
            print('skip', file, error, file=sys.stderr)
            skipped += 1
            continue
        if result is None:
            skipped += 1
            continue
        vb, width, layers = result
        layers = merge(layers)
        if not layers:
            skipped += 1
            continue
        body = '|'.join('%s%s%s:%s' % (m, 'e' if eo else '', c, d) for m, c, d, eo in layers)
        lines.append('%s\t%s\t%s\t%s' % (name + suffix, vb, fmt(width), body))
    return lines, skipped
