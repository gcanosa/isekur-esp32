"""Build step: pack.py <project> <out>: the webchat page gzipped, every theme in one file."""
import gzip, pathlib, re, sys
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
(out / "themes.txt").write_text("".join(f"%%{t.stem}\n{t.read_text()}\n" for t in sorted((src / "themes").glob("*.theme"))))
