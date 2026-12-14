"""Build step: pack.py <project> <out>: the webchat page gzipped, every theme in one file."""
import gzip, pathlib, re, sys
src, out = map(pathlib.Path, sys.argv[1:3])
ver = re.search(r'ISEKUR_VERSION "(.+)"', (src / "main/irc.h").read_text()).group(1)
page = (src / "web/index.html").read_text().replace("@ISEKUR_VERSION@", ver)
(out / "index.html.gz").write_bytes(gzip.compress(page.encode(), 9, mtime=0))
(out / "themes.txt").write_text("".join(f"%%{t.stem}\n{t.read_text()}\n" for t in sorted((src / "themes").glob("*.theme"))))
