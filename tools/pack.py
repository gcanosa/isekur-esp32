"""Build step: pack.py <project> <out>: the webchat page gzipped, every theme in one file."""
import gzip, math, pathlib, re, sys
src, out = map(pathlib.Path, sys.argv[1:3])
ver = re.search(r'ISEKUR_VERSION "(.+)"', (src / "main/irc.h").read_text()).group(1)
page = (src / "web/index.html").read_text().replace("@ISEKUR_VERSION@", ver)
# the plugin window: here the four are built in, so no catalog, scopes, reload or remove
hide = "<style>#plugtabs,#plugref,#plugcfg>.top,#pluglist .b>button:nth-child(3),#pluglist .b>button.del{display:none!important}</style>"
assert page.count("</head>") == 1 and page.count('id="plugtabs"') == 1
page = page.replace("</head>", hide + "</head>")
logo = '<img src="/icon-192.png" alt="" width="96" height="96" style="display:block;margin:0 auto 6px;border-radius:22px">'
assert page.count("<h1>iSekur</h1>") == 1
page = page.replace("<h1>iSekur</h1>", logo + "<h1>iSekur</h1>")
(out / "index.html.gz").write_bytes(gzip.compress(page.encode(), 9, mtime=0))

# own_nick_color: iSekur's distinct_nick (src/config.cpp), worked out here so the board doesn't: a color for your own nick
# that none of the palette has, as light, colorful and readable as it. Each theme gets "self_nick" in its [layout]
NAMES = {"black": 0x000000, "red": 0xcd3131, "green": 0x0dbc79, "yellow": 0xe5e510, "blue": 0x2472c8, "magenta": 0xbc3fbc, "cyan": 0x11a8cd,
         "white": 0xe5e5e5, "grey": 0x808080, "gray": 0x808080, "orange": 0xff8700, "pink": 0xff5fd7, "purple": 0x8700ff, "brightwhite": 0xffffff}
def xterm(i):
    base = [0x000000, 0x800000, 0x008000, 0x808000, 0x000080, 0x800080, 0x008080, 0xc0c0c0, 0x808080, 0xff0000, 0x00ff00, 0xffff00, 0x0000ff, 0xff00ff, 0x00ffff, 0xffffff]
    if i < 16: return base[i]
    if i < 232:
        i -= 16; v = lambda x: 55 + x * 40 if x else 0
        return v(i // 36) << 16 | v(i // 6 % 6) << 8 | v(i % 6)
    g = 8 + (i - 232) * 10
    return g << 16 | g << 8 | g
def color(t):
    if not t or t == "default": return -1
    if t[0] == "#" and len(t) == 7: return int(t[1:], 16)
    if t[0].isdigit(): return xterm(int(re.match(r"\d+", t).group()) & 255)
    return NAMES.get(t, -1)
def lin(c8):
    c = c8 / 255.0
    return c / 12.92 if c <= 0.04045 else ((c + 0.055) / 1.055) ** 2.4
def lum(c): return 0.2126 * lin(c >> 16 & 255) + 0.7152 * lin(c >> 8 & 255) + 0.0722 * lin(c & 255)
def ratio(a, b):
    x, y = lum(a) + 0.05, lum(b) + 0.05
    return x / y if x > y else y / x
def to_lab(c):
    r, g, b = lin(c >> 16 & 255), lin(c >> 8 & 255), lin(c & 255)
    X = (0.4124564 * r + 0.3575761 * g + 0.1804375 * b) / 0.95047; Y = 0.2126729 * r + 0.7151522 * g + 0.0721750 * b
    Z = (0.0193339 * r + 0.1191920 * g + 0.9503041 * b) / 1.08883
    f = lambda v: math.copysign(abs(v) ** (1 / 3), v) if v > 216.0 / 24389 else (24389.0 / 27 * v + 16) / 116
    return (116 * f(Y) - 16, 500 * (f(X) - f(Y)), 200 * (f(Y) - f(Z)))
def from_lab(L, a, b):
    fy = (L + 16) / 116; fx = fy + a / 500; fz = fy - b / 200
    inv = lambda v: v * v * v if v * v * v > 216.0 / 24389 else (116 * v - 16) / (24389.0 / 27)
    X, Y, Z = inv(fx) * 0.95047, inv(fy), inv(fz) * 1.08883
    out = 0
    for v in (3.2404542 * X - 1.5371385 * Y - 0.4985314 * Z, -0.9692660 * X + 1.8760108 * Y + 0.0415560 * Z, 0.0556434 * X - 0.2040259 * Y + 1.0572252 * Z):
        if v < -0.002 or v > 1.002: return -1
        v = min(max(v, 0.0), 1.0)
        x = 255 * (12.92 * v if v <= 0.0031308 else 1.055 * v ** (1 / 2.4) - 0.055)
        out = out << 8 | int(math.floor(x + 0.5))  # std::lround
    return out
def delta_e(x, y): return math.sqrt(sum((p - q) ** 2 for p, q in zip(x, y)))
def distinct_nick(colors, nicks):
    if len(nicks) < 2: return -1
    d = colors.get("default", "").split(); fg = color(d[0]) if d else -1; bg = color(d[1]) if len(d) > 1 else -1
    ms = colors.get("msg_self", "").split(); self = color(ms[0]) if ms else -1
    if bg < 0: bg = 0xffffff if fg >= 0 and lum(fg) < 0.4 else 0x000000
    pal = [to_lab(c) for c in nicks]
    lo = min(l[0] for l in pal); hi = max(l[0] for l in pal); ks = [math.hypot(l[1], l[2]) for l in pal]; cl = min(ks); ch = max(ks)
    weakest = min([21] + [ratio(c, bg) for c in nicks]); need = min(4.5, max(3.0, weakest))
    base = to_lab(self if self >= 0 else nicks[0]); bk = math.hypot(base[1], base[2])
    for margin in (0.0, 6.0, 12.0, 20.0):
        allp = []
        a, b = max(15.0, lo - margin), min(90.0, hi + margin)
        for li in range(9):
            for k in (max(cl, 25.0), (max(cl, 25.0) + ch) / 2 + margin, ch + margin):
                for h in range(0, 360, 3):
                    L = a + (b - a) * li / 8
                    c = from_lab(L, k * math.cos(h * math.pi / 180), k * math.sin(h * math.pi / 180))
                    if c < 0 or ratio(c, bg) < need: continue
                    x = to_lab(c)
                    allp.append((c, min(delta_e(x, q) for q in pal), math.hypot(x[0] - base[0], math.hypot(x[1], x[2]) - bk)))
        best = max([0] + [q[1] for q in allp])
        if best >= 25: break
    best = max([0] + [q[1] for q in allp]); pick = None
    for q in allp:
        if q[1] >= best * 0.85 and (pick is None or q[2] < pick[2]): pick = q
    return pick[0] if pick else -1
def with_self(text):
    sec, colors, nicks = "", {}, []
    for raw in text.splitlines():
        l = raw.strip()
        if not l or l[0] in "#;": continue
        if l[0] == "[": sec = l.strip("[]").strip(); continue
        if "=" not in l: continue
        k, v = (x.strip() for x in l.split("=", 1))
        v = re.split(r"\s;", v)[0].strip()
        if sec == "colors": colors[k] = v
        if sec == "nicks" and k == "palette": nicks = [c for c in map(color, v.split()) if c >= 0] if all(color(c) >= 0 for c in v.split()) else []
    c = distinct_nick(colors, nicks)
    return text + (f"\n[layout]\nself_nick = #{c:06x}\n" if c >= 0 else "")
(out / "themes.txt").write_text("".join(f"%%{t.stem}\n{with_self(t.read_text())}\n" for t in sorted((src / "themes").glob("*.theme"))))
