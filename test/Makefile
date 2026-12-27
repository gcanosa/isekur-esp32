OPENSSL ?= $(shell brew --prefix openssl@3 2>/dev/null)
SSL = $(if $(OPENSSL),-I$(OPENSSL)/include -L$(OPENSSL)/lib) -lcrypto  # e2e.cpp: OpenSSL here, PSA on the board

test:
	mkdir -p ../build-host
	python3 ../tools/pack.py .. ../build-host
	$(CXX) -std=c++17 -g -Wall -Wextra -fsanitize=address,undefined -o ../build-host/test test.cpp ../main/text.cpp ../main/core.cpp ../main/extra.cpp ../main/plugins.cpp ../main/logs.cpp ../main/emoji.cpp ../main/e2e.cpp ../main/bouncer.cpp ../main/cmds.cpp ../main/keys.cpp ../main/ircv3.cpp ../main/backup.cpp ../main/update.cpp ../main/help.cpp $(SSL) ../main/webmsg.cpp ../main/snotice.cpp ../main/tui.cpp
	../build-host/test ../build-host/themes.txt ../build-host/web.jsonl
	python3 -c "import json; [json.loads(l) for l in open('../build-host/web.jsonl')]"
.PHONY: test

zones:  # main/zones.inc from this computer's tzdata
	python3 -c "import pathlib as P; r=P.Path('/usr/share/zoneinfo'); n=sorted({l.split('\t')[2].strip() for l in open(r/'zone.tab') if l[0]!='#'}|{'UTC'}); P.Path('../main/zones.inc').write_text('// tzdata '+(r/'+VERSION').read_text().strip()+' (public domain): each zone name and its POSIX rule, from /usr/share/zoneinfo. make -C test zones writes it again.\nstatic const char ZONES[] =\n'+chr(10).join('    \"'+x+' '+(r/x).read_bytes().split(b'\n')[-2].decode()+'\\\\n\"' for x in n)+';\n')"
.PHONY: zones
