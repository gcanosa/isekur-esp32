// make -C test: the core, the terminal and the webchat messages on a PC, no board.
#undef NDEBUG
#include "../main/irc.h"
#include <cassert>
#include <cstdio>
#include <fstream>
#include <iterator>

static std::string all(const std::vector<std::string>& v) { std::string o; for (auto& s : v) o += s; return o; }
static bool has(const std::string& s, const std::string& x) { return s.find(x) != std::string::npos; }

int main(int, char** argv) {
    std::ifstream f(argv[1]);
    std::string themes((std::istreambuf_iterator<char>(f)), {});
    themes_blob = themes;
    for (auto& n : theme_names()) { Theme t; assert(load_theme(n, t) && !t.el.empty()); }
    assert(theme_names().size() == 46);

    long long clock = 1000000;
    Core c;
    c.now_ms = [&] { return clock; };
    std::vector<std::string> web;
    c.init(ini_parse("[general]\nnick = me\n", false));
    c.cast = [&](const std::string& j) { web.push_back(j); };
    c.exec(c.home, "/server irc.example.org 6697 -tls -name ex -nick me");
    Server* s = c.servers.at(0).get();
    assert(s->want && c.opt("server.ex", "port") == "6697" && c.on("server.ex", "tls") && c.save);
    c.exec(c.home, "/set server.ex.sasl_pass hunter2");
    c.exec(c.home, "/set server.ex.autojoin #auto,#key secret");
    auto feed = [&](const std::string& t) { c.feed(s, t.data(), t.size()); };

    // registration: SASL, then the channels
    c.connected(s);
    assert(has(all(c.take(s)), "NICK me\r\n"));
    feed(":x CAP * LS :sasl=PLAIN server-time multi-prefix foo\r\n");
    assert(all(c.take(s)) == "CAP REQ :multi-prefix sasl server-time\r\n");
    feed(":x CAP * ACK :multi-prefix sasl server-time\r\nAUTHENTICATE +\r\n");
    assert(has(all(c.take(s)), "AUTHENTICATE " + b64(std::string("me\0me\0hunter2", 13)) + "\r\n"));
    feed(":x 903 me :ok\r\n:x 433 * me :in use\r\n");
    assert(has(all(c.take(s)), "NICK me_\r\n"));
    feed(":x 001 me_ :Welcome\r\n:x 005 me_ PREFIX=(qo");
    feed("v)~@+ NETWORK=ExNet CHANMODES=b,k,l,nt :are supported\r\n");  // split anywhere
    std::string j = all(c.take(s));
    assert(has(j, "JOIN #auto\r\n") && has(j, "JOIN #key secret\r\n") && s->network == "ExNet");
    feed(":me_!u@h JOIN #auto\r\n:x 332 me_ #auto :hi there\r\n:x 353 me_ = #auto :~@bob +al me_\r\n:x 366 me_ #auto :End\r\n");
    Buffer* b = c.find(s, "#AUTO");
    assert(b && b->joined && b->nicks.size() == 3 && b->nicks["bob"].prefix == "~@" && b->topic == "hi there" && c.active == b);
    feed(":bob!u@h MODE #auto +vk-o al key bob\r\n");
    assert(b->nicks["bob"].prefix == "~" && b->key == "key" && b->modes == "k");
    feed("@time=2026-12-14T20:38:22.000Z :bob!u@h PRIVMSG #auto :me_: hello\r\n");
    assert(b->lines.back().hilight && b->lines.back().ts == 1797280702);
    feed(":bob!u@h PRIVMSG #auto :awesome_stuff\r\n");
    assert(!b->lines.back().hilight);
    feed(":bob!u@h PRIVMSG me_ :psst\r\n:bob!u@h NICK rob\r\n");
    assert(c.find(s, "rob") && b->nicks.count("rob") && !b->nicks.count("bob"));

    // sending: long lines cut between characters, nothing smuggled past a newline
    clock += 60000, c.take(s);
    std::string e;
    while (e.size() < 900) e += "é";
    c.exec(b, e);
    for (auto& l : c.take(s)) { assert(l.size() <= 512); size_t i = l.size() - 3; assert(((unsigned char)l[i] & 0xc0) == 0x80); }
    c.send(s, "PRIVMSG x :a\r\nQUIT");
    clock += 60000;
    assert(all(c.take(s)) == "PRIVMSG x :aQUIT\r\n");
    for (int i = 0; i < 20; i++) c.send(s, "X");
    clock += 60000;
    assert(c.take(s).size() == 5);  // flood control
    clock += 2000;
    assert(c.take(s).size() == 1);
    s->sendq.clear();

    // hostile lines: no crash, and no escape reaches the terminal
    for (const char* l : {"\r\n", ":\r\n", ":x\r\n", "MODE\r\n", ":a!b@c MODE #auto +oooo\r\n", ":x 353\r\n", ":x 005 me PREFIX=( PREFIX :x\r\n", "PRIVMSG\r\n", ":a!b@c PRIVMSG me_ :\1\r\n",
                          ":a!b@c PRIVMSG me_ :\1\1\r\n", ":a!b@c KICK\r\n", "@time=x;y :a!b@c NICK\r\n", "CAP\r\n", ":x 324\r\n", ":a!b@c PRIVMSG #auto :\x1b]0;pwn\7\x9b" "31m\x03" "4,\x03\x04zz\r\n"}) feed(l);
    feed(":x 005 me_ PREFIX=(qov)~@+ :x\r\n");
    Tui t(c);
    for (auto [w, h] : {std::pair<int, int>{100, 30}, {20, 6}, {60, 10}, {0, 0}, {9999, 9999}}) {
        t.resize(w, h);
        std::string o = t.render();
        assert(!has(o, "]0;") || !has(o, "\x1b]")), assert(!has(o, "\x9b")), assert(t.render().empty());
    }
    for (int i = 0; i < 200; i++) feed(":x!u@h PRIVMSG #auto :" + std::string(i * 3 % 450, "a 中"[i % 5 ? 0 : 1]) + "中文 line\r\n");
    c.select(b), t.resize(100, 30), t.render();
    t.input("\x1b[5~", 4), assert(has(t.render(), "scrolled back"));
    t.input("\x1b[6~", 4), t.render();
    t.input("ro\thi \xc3", 7), t.input("\xa9\x7f", 2);
    clock += 60000, c.take(s);
    t.input("\r", 1);
    assert(all(c.take(s)) == "PRIVMSG #auto :rob: hi \r\n");
    t.input("\x1b[200~a\nb\x1b[201~", 15);
    assert(c.take(s).empty());  // a paste waits for Enter
    t.input("\x1b" "d", 2), assert(t.quit);

    // the webchat
    assert(!has(all(web), "hunter2"));
    std::string set = all(c.web_input("{\"t\":\"settings\",\"buf\":1}"));
    assert(has(set, "sasl_pass") && !has(set, "hunter2"));
    c.web_input("{\"t\":\"input\",\"buf\":" + std::to_string(b->id) + ",\"text\":\"from \\u00e9 web\"}");
    assert(b->lines.back().text == "from é web");
    for (const char* x : {"", "{", "[]", "{\"t\":\"more\",\"buf\":1,\"before\":-5}", "{\"t\":\"input\"}", "{\"t\":\"menu\",\"buf\":1}"}) c.web_input(x);
    std::ofstream js(argv[2]);  // run.py's json check reads these
    for (auto& l : c.web_snapshot()) js << l << "\n";
    for (auto& l : web) js << l << "\n";
    js << set << "\n";

    // a drop: back with the same channels; gone for good when removed
    c.disconnected(s, "test");
    assert(!b->joined && b->want && s->retry_at > clock);
    c.connected(s), feed(":x 001 me :hi\r\n");
    assert(has(all(c.take(s)), "JOIN #auto key\r\n"));
    c.exec(c.home, "/server rename ex two");
    assert(c.opt("server.two", "host") == "irc.example.org" && !c.cfg.count("server.ex"));
    c.exec(b, "/server del two");
    assert(c.servers.empty() && c.bufs.size() == 1 && c.active == c.home && !c.cfg.count("server.two"));
    assert(ini_parse(ini_write(c.cfg), false) == c.cfg);
    puts("ok");
}
