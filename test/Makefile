test:
	mkdir -p ../build-host
	python3 ../tools/pack.py .. ../build-host
	$(CXX) -std=c++17 -g -Wall -Wextra -fsanitize=address,undefined -o ../build-host/test test.cpp ../main/text.cpp ../main/core.cpp ../main/extra.cpp ../main/webmsg.cpp ../main/tui.cpp
	../build-host/test ../build-host/themes.txt ../build-host/web.jsonl
	python3 -c "import json; [json.loads(l) for l in open('../build-host/web.jsonl')]"
.PHONY: test
