// make -C test: the core, the terminal and the webchat messages on a PC, no board.
#undef NDEBUG
#include "../main/irc.h"
#include <algorithm>
#include <cassert>
#include <cstring>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <unistd.h>

static std::string all(const std::vector<std::string>& v) { std::string o; for (auto& s : v) o += s; return o; }
static bool has(const std::string& s, const std::string& x) { return s.find(x) != std::string::npos; }
static std::string plain(const std::string& s) {  // a drawn screen without its colors
    std::string o;
    for (size_t i = 0; i < s.size();) {
        if (s[i] == '\x1b' && i + 1 < s.size() && s[i + 1] == '[') {
            size_t e = i + 2;
            while (e < s.size() && !(s[e] >= 0x40 && s[e] <= 0x7e)) e++;
            if (s[e] == 'm') { i = e + 1; continue; }
        }
        o += s[i++];
    }
    return o;
}

// what the December audit found: each of these failed before
static void audit() {
    assert(lock_key("1.2.3.4") == "1.2.3.4" && lock_key("::ffff:1.2.3.4") == "1.2.3.4" && lock_key("?") == "?");
    assert(lock_key("2001:db8:1:2:3:4:5:6") == lock_key("2001:db8:1:2::9") && lock_key("2001:db8:1:3::1") != lock_key("2001:db8:1:2::9"));
    long long clock = 1000000;
    Core c;
    c.now_ms = [&] { return clock; };
    c.init(ini_parse("[general]\nnick = me\n", false));
    c.exec(c.home, "/server irc.example.org 6697 -tls -name ex -nick me");
    Server* s = c.servers.at(0).get();
    c.exec(c.home, "/set server.ex.sasl_pass x"), c.exec(c.home, "/set server.ex.autojoin #k key1,#b,#a");
    auto feed = [&](const std::string& t) { c.feed(s, t.data(), t.size()); };
    auto sent = [&] {  // all that waits, the flood limit aside
        std::vector<std::string> o;
        for (size_t n = 1; n; ) { clock += 60000; auto v = c.take(s); n = v.size(), o.insert(o.end(), v.begin(), v.end()); }
        return o;
    };
    auto shown = [&](const std::string& x) { for (auto& b : c.bufs) for (auto& l : b->lines) if (has(l.text, x)) return true; return false; };
    c.connected(s), sent();
    {  // CAP REQ in lines that fit, SASL only when the last one is answered, a refused line doesn't lose the others
        feed(":x CAP * LS * :sasl server-time multi-prefix away-notify znc.in/self-message echo-message message-tags batch draft/chathistory draft/message-redaction draft/read-marker setname draft/pre-away\r\n"
             ":x CAP * LS :draft/account-registration account-notify extended-join chghost userhost-in-names invite-notify account-tag cap-notify standard-replies draft/channel-rename labeled-response "
             "draft/event-playback draft/multiline extended-monitor draft/metadata-2 draft/no-implicit-names draft/extended-isupport draft/search draft/netsplit znc.in/playback soju.im/bouncer-networks\r\n");
        auto v = sent();
        std::vector<std::string> req;
        for (auto& l : v) if (l.rfind("CAP REQ :", 0) == 0) assert(l.size() <= 420), req.push_back(l.substr(9, l.size() - 11));
        assert(req.size() >= 2 && s->cap_wait == (int)req.size());
        for (size_t i = 0; i < req.size(); i++) {
            feed(":x CAP * " + std::string(i ? "ACK" : "NAK") + " :" + req[i] + "\r\n");
            auto o = all(sent());
            assert((has(o, "AUTHENTICATE") || has(o, "CAP END")) == (i + 1 == req.size()));
        }
        assert(!s->caps.empty());
    }
    feed(":x 001 me :Welcome\r\n:x 005 me PREFIX=(ov)@+ STATUSMSG=@+ WHOX :x\r\n:me!u@h JOIN #a\r\n:x 353 me = #a :@bob me\r\n:x 366 me #a :End\r\n");
    Buffer* b = c.find(s, "#a");
    assert(b && b->joined), sent();
    c.exec(s->status, "/autojoin"), assert(has(s->status->lines.back().text, "#k (key), #b, #a"));
    feed(":bob!u@h PRIVMSG @#a :ops only\r\n"), assert(has(b->lines.back().text, "[@#a]") && has(b->lines.back().text, "ops only"));
    feed(":bob!u@h PRIVMSG #a :all\r\n"), assert(b->lines.back().text == "all");
    s->caps.insert("message-tags"), feed("@+typing=active :bob!u@h TAGMSG #a\r\n"), assert(b->typing.size() == 1);
    feed(":bob!u@h PART #a\r\n"), assert(b->typing.empty());
    feed(":x 443 me #a :is already on channel\r\n"), assert(!shown("is already on channel"));
    feed(":x 443 me zoe #a :is already on channel\r\n"), assert(shown("is already on channel"));
    // a joiner's account, on a server with no extended-join
    s->caps.insert("account-notify"), s->caps.erase("extended-join"), sent();
    feed(":zed!u@h JOIN #a\r\n"), assert(has(all(sent()), "WHO zed %tuhnfar,778"));
    feed(":x 354 me 778 u h zed G zacc :Zed Z\r\n:x 315 me zed :End\r\n"), assert(b->nicks["zed"].account == "zacc" && b->nicks["zed"].away && b->nicks["zed"].realname == "Zed Z");
    // 510 bytes, never half a character, tags apart
    std::string t = "TOPIC #a :";
    while (t.size() < 509) t += "a";
    c.exec(b, "/raw " + t + "\u00e9\u00e9");
    auto v = sent();
    assert(v.size() == 1 && v[0].size() == 511 && v[0][508] == 'a');
    {  // the nick list: one join is one nick, not the list
        std::string n;
        for (int i = 0; i < 400; i++) n += " user" + std::to_string(i);
        for (size_t i = 0; i < n.size(); i += 400) feed(":x 353 me = #a :" + n.substr(i, 400) + "\r\n");
        std::vector<std::string> web;
        c.cast = [&](const std::string& j) { web.push_back(j); };
        c.select(b), clock += 2000, c.tick(), clock += 2000, c.tick(), web.clear();
        feed(":newbie!u@h JOIN #a\r\n:zed!u@h PART #a\r\n"), clock += 100, c.tick();
        std::string o = all(web);
        assert(has(o, "\"t\":\"nk\"") && has(o, "\"newbie\"") && has(o, "\"del\":[\"zed\"]") && o.size() < 3000);
        c.cast = nullptr, c.tick();
    }
    {  // the bouncer's welcome: long replays are cut to fit, the client isn't dropped, and later the usual room holds
        c.cfg["bnc"]["replay"] = "300";
        for (int k = 0; k < 12; k++) {
            std::string ch = "#c" + std::to_string(k);
            feed(":me!u@h JOIN " + ch + "\r\n");
            for (int i = 0; i < 300; i++) feed(":bob!u@h PRIVMSG " + ch + " :" + std::to_string(i) + std::string(80, 'x') + "\r\n");
        }
        auto p = std::make_shared<BncClient>();
        p->ip = "1.2.3.4", c.bnc_add(p), c.bnc_line(*p, "PASS u/ex:pw"), c.bnc_line(*p, "NICK me"), c.bnc_line(*p, "USER u 0 * :u"), c.bnc_login(*p, true);
        assert(p->on && !p->done && p->out_bytes > 100000 && p->out_bytes < 400000 && p->room == p->out_bytes + 256 * 1024);
        std::string o;
        for (auto& l : p->out) o += l;
        for (int k = 0; k < 12; k++) assert(has(o, "PRIVMSG #c" + std::to_string(k) + " :299x"));  // each chat its newest
    }
    {  // passwords are checked off the lock: one at a time, and the answer may come after its tab is gone
        std::function<void()> later;
        c.hash_pw = [](const std::string& p) { return "h:" + p; }, c.check_pw = [](const std::string& p, const std::string& h) { return h == "h:" + p; };
        c.cfg["general"]["lock"] = "on", c.cfg["general"]["lock_password_hash"] = "h:right";
        c.work = [&](std::function<std::string()> job, std::function<void(const std::string&)> done) { later = [job, done] { done(job()); }; return true; };
        std::string got = "-", second;
        c.lock_try("wrong", "", [&](const std::string& e) { got = e; }), c.lock_try("right", "", [&](const std::string& e) { second = e; });
        assert(got == "-" && has(second, "Still checking")), later(), assert(got == "Wrong password" && !c.lock_busy);
        c.lock_try("right", "", [&](const std::string& e) { got = e; }), later(), assert(got.empty() && !c.lock_fails);
        c.work = [](auto, auto) { return false; };  // no memory for the task: here and now
        c.lock_try("right", "", [&](const std::string&) { got = "done"; }), assert(got == "done");
        c.work = nullptr, c.cfg["general"].erase("lock"), c.cfg["general"].erase("lock_password_hash");
    }
    {  // emoji: prefix first, the whole name, not under two letters; the terminal's Tab
        auto m = emoji_match(":smi");
        assert(m.size() > 3 && m.size() <= 30 && m[0].second.rfind(":smi", 0) == 0 && emoji_match(":s").empty() && emoji_match("smi").empty());
        assert(emoji_match(":smile:").size() == 1 && emoji_match(":smile:")[0].first == "\U0001F604");
        c.select(b);
        Tui u(c);
        u.resize(100, 30), u.input("hi :smile:", 10), assert(has(u.render(), "\U0001F604"));
        u.input("\t", 1), sent(), u.input("\r", 1), assert(has(all(sent()), "PRIVMSG #a :hi \U0001F604"));
    }
    {  // midnights in the terminal, and a fold that stops at one
        Buffer* d = c.find(s, "#c0");
        time_t now = time(nullptr), old = day_of(now).end - 3 * 86400;
        for (auto& l : d->lines) l.ts = old;
        d->lines.back().ts = now, c.select(d);
        Tui u(c);
        u.resize(100, 30);
        std::string fr = u.render();
        assert(has(fr, "end of " + day_of(old).name) && has(fr, "start of " + day_of(now).name) && !has(fr, "end of " + day_of(now).name));
    }
    {  // logs: opened and closed
        char tmp[] = "/tmp/isekur-log-XXXXXX";
        assert(mkdtemp(tmp));
        c.cfg["general"]["log"] = "on", c.card_in(tmp);
        feed(":bob!u@h PRIVMSG #a :logged\r\n"), c.exec(b, "/close"), c.log_flush();
        auto fl = c.log_files();
        assert(fl.size() >= 1);
        std::ifstream in(fl[0].path);
        std::string o((std::istreambuf_iterator<char>(in)), {});
        size_t x = o.find("--- Log opened "), y = o.find("logged"), z = o.find("--- Log closed ");
        assert(x == 0 && y < z && z != std::string::npos && o.find("--- Log opened ", 1) == std::string::npos);
        for (auto& l : c.log_files()) remove(l.path.c_str()), rmdir(l.path.substr(0, l.path.rfind('/')).c_str());
        c.card_gone(""), rmdir(tmp);
    }
    {  // a reminder that came due while the board was off says so, even when the clock is set only after some ticks
        c.exec(c.home, "/plugin enable remind"), c.clock_ok = false, c.plug_tick(), c.clock_ok = true;
        c.cfg["store.remind"]["r7"] = std::to_string(time(nullptr) - 7200) + "\tex\t#c0\ttea", c.plug_tick();
        assert(shown("Reminder: tea (it was due "));
    }
    // an alias that closes its tab stops there
    Buffer* q = c.find(s, "#c1");
    c.exec(q, "/alias bye /close && /me waves"), c.exec(q, "/bye"), assert(!c.find(s, "#c1") && !has(all(sent()), "waves"));
}

// what is kept to do less work says the same as doing it: the local time, a setting's place, a server's time
static void shortcuts() {
    std::string was = getenv("TZ") ? getenv("TZ") : "";
    bool had = getenv("TZ");
    for (const char* tz : {"CET-1CEST,M3.5.0,M10.5.0/3", "<+1030>-10:30<+11>-11,M10.1.0,M4.1.0", "<+0545>-5:45", "PST8PDT,M3.2.0,M11.1.0", "XXX0:44:30", "UTC0"}) {
        setenv("TZ", tz, 1), tzset();
        for (time_t t = 1766500000, i = 0; i < 4000; i++, t += i % 3 ? 7919 : 61) {  // a year, over both changes of the clock
            tm l;
            char a[64], d[32];
            localtime_r(&t, &l);
            for (const char* f : {"%H:%M", "[%H:%M:%S]", "%a %d %b %Y %H:%M:%S %z"}) strftime(a, sizeof a, f, &l), assert(fmt_time(t, f) == a);
            strftime(d, sizeof d, "%a %d %b", &l);
            l.tm_hour = l.tm_min = l.tm_sec = 0, l.tm_isdst = -1, l.tm_mday++;
            Day got = day_of(t);
            assert(got.name == d && got.end == mktime(&l));
        }
    }
    if (had) setenv("TZ", was.c_str(), 1); else unsetenv("TZ");
    tzset();
    for (auto& k : KEYS) {
        const Key* first = nullptr;
        for (auto& x : KEYS) if (!first && !strcmp(x.sec, k.sec) && !strcmp(x.key, k.key)) first = &x;
        assert(key_info(strcmp(k.sec, "server") ? k.sec : "server.net", k.key) == first);
    }
    assert(!key_info("general", "nope") && !key_info("nope", "nick") && !key_info("general", "") && !key_info("general", "zzz"));
    assert(parse_server_time("2026-12-14T20:38:22.000Z") == 1797280702 && parse_server_time("2024-02-29T00:00:00Z") == 1709164800);
    for (const char* bad : {"", "2026-12-14", "2026-1x-14T20:38:22Z", "2026-13-14T20:38:22Z", "1999-12-14T20:38:22Z", "garbage garbage garbage"}) assert(!parse_server_time(bad));
}

// avatars (IRCv3 metadata) and web_nick_grouping, as iSekur's own test has them
static void avatars() {
    long long clock = 1000000;
    Core c;
    c.now_ms = [&] { return clock; };
    c.init(ini_parse("[general]\nnick = me\n[server.ex]\nhost = irc.example.org\nautojoin = #a\n", false));
    Server* s = c.servers.at(0).get();
    auto feed = [&](const std::string& t) { c.feed(s, t.data(), t.size()); };
    auto sent = [&] { std::string o; for (size_t n = 1; n;) { clock += 60000; auto v = c.take(s); n = v.size(), o += all(v); } return o; };
    std::vector<std::string> out;
    c.connected(s), sent();
    feed(":x CAP * LS :message-tags away-notify draft/metadata-2=max-subs=5\r\n"), assert(has(sent(), "draft/metadata-2"));
    feed(":x CAP * ACK :message-tags away-notify draft/metadata-2\r\n:x 001 me :hi\r\n");
    std::string o = sent();
    assert(o.find("JOIN #a") < o.find("METADATA * SUB avatar\r\n") && !has(o, " SET ") && !has(o, "CLEAR"));  // behind the joins; none of ours yet
    feed(":me!u@h JOIN #a\r\n:x 353 me = #a :me @carol Bob[x] dave\r\n:x 366 me #a :End\r\n"), sent();
    Buffer* b = c.find(s, "#a");
    c.web_flush();
    c.cast = [&](const std::string& j) { out.push_back(j); };
    auto web = [&] { out.clear(), clock += 2000, c.web_flush(); return all(out); };
    web();
    size_t n1 = s->status->lines.size() + b->lines.size();
    feed(":x 770 me avatar\r\n:x METADATA carol avatar * :https://x.test/{size}.png\r\n:x 761 me Bob[x] avatar * :https://x.test/bob.png\r\n:x METADATA dave avatar * :http://x.test/plain.png\r\n");
    assert(s->avatars.size() == 2 && s->avatars[irc_lower("Bob[x]")] == "https://x.test/bob.png" && s->status->lines.size() + b->lines.size() == n1);  // https only
    o = web(), assert(has(o, "\"t\":\"nk\"") && has(o, "[\"@\",\"carol\",0,0,\"\",\"\",\"https://x.test/{size}.png\"]") && !has(o, "dave"));  // only who got one goes
    c.exec(b, "/ignore carol"), assert(!has(c.web_buf(b, true), "{size}")), c.exec(b, "/unignore carol"), assert(has(c.web_buf(b, true), "{size}"));
    feed(":carol!c@h NICK carol2\r\n"), assert(!s->avatars.count("carol") && s->avatars.count("carol2"));
    feed(":carol2!c@h NICK carol\r\n:x METADATA dave avatar * :https://x.test/dave.png\r\n:dave!d@h PART #a\r\n"), assert(!s->avatars.count("dave") && s->avatars.count("carol"));
    feed(":x METADATA Bob[x] avatar * :\r\n"), assert(!s->avatars.count(irc_lower("Bob[x]")));
    c.exec(b, "/query carol"), assert(has(c.web_buf(c.active, true), "\"av\":[\"https://x.test/{size}.png\",\"\"]")), c.select(b), sent();
    // ours: kept once the server takes it
    c.exec(b, "/avatar http://x.test/me.png"), assert(sent().empty());
    c.exec(b, "/avatar https://x.test/me.png"), assert(sent() == "METADATA * SET avatar :https://x.test/me.png\r\n" && c.opt("server.ex", "avatar_url").empty());
    feed(":x 761 me me avatar * :https://x.test/me.png\r\n"), assert(c.opt("server.ex", "avatar_url") == "https://x.test/me.png" && s->avatars.count("me") && has(b->lines.back().text, "Your picture on ex: https"));
    c.exec(b, "/avatar https://x.test/me.png"), assert(has(sent(), " SET avatar"));  // the same one: asked again, for an answer
    c.exec(b, "/avatar off"), assert(sent() == "METADATA * CLEAR\r\n" && c.opt("server.ex", "avatar_url") == "off");
    c.exec(b, "/avatar stranger"), assert(sent() == "METADATA stranger GET avatar\r\n");
    feed(":x 761 me stranger avatar * :https://x.test/s.png\r\n"), assert(!s->avatars.count("stranger") && has(b->lines.back().text, "stranger's picture: https"));
    c.exec(b, "/avatar https://x.test/me.png"), sent(), feed(":x 761 me me avatar * :https://x.test/me.png\r\n");
    feed(":x METADATA me avatar * :\r\n"), assert(c.opt("server.ex", "avatar_url") == "off" && !s->avatars.count("me"));  // an oper took it away: not sent again at the next connect
    feed(":x 774 me #a 5\r\n"), assert(s->av_sync.count("#a"));
    s->av_sync["#a"] = 1, clock += 2000, c.tick(), clock += 2000, c.tick(), assert(sent() == "METADATA #a SYNC\r\n");
    assert(!c.value_err("general", "avatar_url", "https://" + std::string(500, 'x')).empty() && c.value_err("general", "avatar_url", "off").empty());
    // off and on again, the server's answers late
    c.exec(b, "/set server.ex.avatars off"), assert(sent() == "CAP REQ :-draft/metadata-2\r\n" && s->avatars.empty());
    feed(":x METADATA carol avatar * :https://x.test/late.png\r\n"), assert(s->avatars.empty());
    c.exec(b, "/set server.ex.avatars on"), assert(sent().empty());
    feed(":x CAP me ACK :-draft/metadata-2\r\n"), assert(sent() == "CAP REQ :draft/metadata-2\r\n" && !s->caps.count("draft/metadata-2"));
    feed(":x CAP me ACK :draft/metadata-2\r\n"), assert(has(sent(), "SUB avatar"));
    feed(":x METADATA carol avatar * :https://x.test/c.png\r\n:x CAP me DEL :draft/metadata-2\r\n"), assert(s->avatars.empty() && !s->caps.count("draft/metadata-2"));
    c.exec(b, "/set server.ex.avatars off"), feed(":x CAP me NEW :draft/metadata-2\r\n"), assert(sent().empty());  // off: not asked for
    // no end of them: a server can't fill the memory
    c.exec(b, "/set server.ex.avatars on"), sent();
    for (int i = 0; i < 1500; i++) feed(":x METADATA n" + std::to_string(i) + " avatar * :https://x.test/n.png\r\n");
    assert(s->avatars.size() == 1000);
    assert(has(c.web_theme(), "\"group\":\"on\"")), c.exec(b, "/set web_nick_grouping off"), assert(has(all(out), "\"group\":\"off\""));
}

// iSekur 0.6.4's: tab numbers, the console's fold, /whowas, /topic's answer, /markall, what the bouncer's clients don't hear, soju's blocked nicks
static void since_063() {
    long long clock = 1000000;
    Core c;
    c.now_ms = [&] { return clock; };
    c.init(ini_parse("[general]\nnick = me\n[server.ex]\nhost = irc.example.org\nautojoin = #a\n[server.two]\nhost = irc2.example.org\n", false));
    Server* s = c.servers.at(0).get();
    auto feed = [&](const std::string& t) { c.feed(s, t.data(), t.size()); };
    auto sent = [&] { std::string o; for (size_t n = 1; n;) { clock += 60000; auto v = c.take(s); n = v.size(), o += all(v); } return o; };
    auto last = [](Buffer* b) { return b->lines.empty() ? std::string() : b->lines.back().text; };
    c.connected(s), sent();
    feed(":x CAP * LS :server-time causal.agency/passive\r\n"), assert(!has(sent(), "passive"));  // asked for only with bouncer_passive on
    feed(":x CAP * ACK :server-time\r\n:x 001 me :hi\r\n:me!u@h JOIN #a\r\n:x 332 me #a :the topic\r\n:x 353 me = #a :me @carol troll\r\n:x 366 me #a :End\r\n"), sent();
    Buffer *b = c.find(s, "#a"), *st = s->status, *two = c.servers.at(1)->status;
    c.select(b);

    // numbers: the console 0, the first network 1, whatever is under the console
    assert(c.tab_num(c.home) == 0 && c.tab_num(st) == 1 && c.tab_num(b) == 2 && c.tab_num(two) == 3);
    assert(!c.console_tabs()), c.exec(c.home, "/fold"), assert(c.home->lines.back().kind == LK::ERROR && !c.home->collapsed);
    c.exec(b, "/guide");
    Buffer* g = c.active;
    assert(g->name == "*guide" && c.console_tabs() && c.tab_num(g) == -1 && c.num_tag(g).empty() && c.tab_num(st) == 1 && c.num_tag(b) == "2:");
    for (auto& x : {"", "x", "99", "-1", "1234567", "2x"}) assert(!c.by_num(x));
    c.exec(g, "/win 2"), assert(c.active == b);
    c.exec(b, "/win 99"), assert(c.active == b);
    c.exec(b, "/win 0"), assert(c.active == c.home);
    Tui t(c);
    t.resize(100, 30), c.select(b);
    auto draw = [&] { return t.resize(100, 30), plain(t.render()); };  // the whole screen, not what changed
    auto key = [&](const char* k) { t.input(k, strlen(k)); };
    key("\x1b" "0"), assert(c.active == c.home);
    key("\x1b" "0"), assert(c.active == b);  // and back
    key("\x1b" "3"), assert(c.active == two);
    key("\x1b" "0"), key("\x1b" "0"), assert(c.active == two), c.select(b);
    for (const char* pos : {"left", "right", "top"}) {
        c.exec(c.home, std::string("/set tab_bar_position ") + pos);
        std::string o = draw();
        assert(has(o, *pos == 't' ? " 2:#a " : "2") && has(o, "*guide") && has(o, "2:ex/#a"));
        c.exec(c.home, "/set tab_numbers off"), o = draw();
        assert(!has(o, " 2:#a ") && has(o, "#a") && has(o, "2:ex/#a"));  // the status bar still says it
        c.exec(c.home, "/set tab_numbers on");
    }
    assert(has(c.web_theme(), "\"tn\":1") && has(c.web_theme(), "\"ico\":1"));
    c.exec(c.home, "/set tab_numbers off"), c.exec(c.home, "/set web_tab_icons off"), assert(has(c.web_theme(), "\"tn\":0") && has(c.web_theme(), "\"ico\":0"));
    c.exec(c.home, "/set tab_numbers on"), c.exec(c.home, "/set web_tab_icons on");

    // the console's tabs fold as a network's do
    auto menu = [&](Buffer* x) { std::string o; for (auto& i : c.tab_menu(x)) o += i.first + "=" + i.second + ";"; return o; };
    assert(has(menu(c.home), "Hide its tabs=/fold;"));
    c.exec(g, "/fold"), assert(c.home->collapsed && !st->collapsed && has(c.web_buf(c.home, false), "\"fold\":1") && has(menu(c.home), "Show its tabs=/fold;"));
    c.exec(c.home, "/set tab_bar_position left"), c.select(b);
    std::string o = draw();
    assert(has(o, "CMD") && has(o, "+1") && !has(o, "\u2514 *guide") && has(o, "\u2514 #a"));
    c.select(c.home), key("\x0e"), assert(c.active == st);  // Ctrl+N: past the hidden one
    c.web_input("{\"t\":\"fold\",\"buf\":" + std::to_string(c.home->id) + "}"), assert(!c.home->collapsed && has(draw(), "\u2514 *guide"));
    c.exec(c.home, "/fold"), c.close(g), assert(!has(draw(), " +0")), c.home->collapsed = false;
    c.select(b);

    // /topic asks the server: who set it and when, as on joining; another channel's answers where it was asked
    c.exec(b, "/topic"), assert(sent() == "TOPIC #a\r\n");
    feed(":x 332 me #a :the topic\r\n:x 333 me #a carol!u@h 1700000000\r\n");
    assert(b->lines[b->lines.size() - 2].text == "Topic: the topic" && last(b).rfind("Topic set by carol on 2023-11-", 0) == 0);
    assert(topic_label(b->lines[b->lines.size() - 2]) == 7 && !topic_label(b->lines.back()));
    c.exec(b, "/topic #far"), assert(sent() == "TOPIC #far\r\n");
    feed(":x 332 me #far :over there\r\n:x 333 me #far bob 1700000000\r\n");
    const Line& far = b->lines[b->lines.size() - 2];
    assert(far.text == "Topic of #far: over there" && far.kind == LK::TOPIC && topic_label(far) == 15 && has(last(b), "Topic set by bob on ") && b->topic == "the topic");
    feed(":carol!u@h TOPIC #a :new one\r\n"), assert(!topic_label(b->lines.back()) && b->topic == "new one");

    // /whowas: a block for each time, the newest first
    c.exec(b, "/whowas"), assert(b->lines.back().kind == LK::ERROR && sent().empty());
    c.exec(b, "/whowas bob 2"), assert(sent() == "WHOWAS bob 2\r\n");
    size_t n = b->lines.size();
    feed(":x 314 me bob ~b old.host * :Bob B\r\n:x 312 me bob hub.example :Fri Jan 1 20:00:00 2027\r\n:x 330 me bob bobacc :was logged in as\r\n"
         ":x 314 me bob ~b older.host * :Bob\r\n:x 369 me bob :End of WHOWAS\r\n");
    assert(b->lines.size() == n + 2 && s->whois.empty() && s->who.empty());
    const Line w1 = b->lines[n], w2 = b->lines[n + 1];
    assert(w1.text.rfind("╭─ bob ─ whowas ─", 0) == 0 && has(w1.text, "│ Address    ~b@old.host") && has(w1.text, "│ Account    bobacc") && has(w1.text, "│ Server     hub.example\n") && has(w1.text, "│ Last seen  Fri Jan 1 20:00:00 2027"));
    assert(has(w2.text, "~b@older.host") && has(w2.text, "Last seen  earlier") && w1.badge_kind == 'w' && !strcmp(whois_key(w1.text), "whowas"));
    assert(whois_own("$nick was $account on $server, $seen", w1.text)[0] == "bob was bobacc on hub.example, Fri Jan 1 20:00:00 2027");
    assert(has(draw(), "╭─ bob ─ whowas ─"));
    Theme keep = c.theme;
    assert(load_theme("mirc", c.theme) && c.theme.formats.count("whowas") && !has(draw(), "╭─ bob")), c.theme = keep;
    feed(":x 406 me ghost :There was no such nickname\r\n:x 369 me ghost :End of WHOWAS\r\n"), assert(has(b->lines.back().text + b->lines[b->lines.size() - 2].text, "There was no such nickname"));
    feed(":x 311 me al u h * :Al\r\n:x 312 me al hub.example :The hub\r\n:x 318 me al :End\r\n"), assert(!strcmp(whois_key(last(b)), "whois") && has(last(b), "hub.example  The hub"));

    // a server's notice said to a channel is the channel's; a private one's copy in the console names who it is from
    n = st->lines.size(), feed(":irc.x NOTICE #a :to you all\r\n"), assert(last(b) == "to you all" && st->lines.size() == n);
    c.select(two), feed(":carol!u@h NOTICE me :me: look here\r\n");  // no query open: in the network's tab
    assert(has(last(c.home), "[ex/carol]") && has(last(c.home), "look here") && has(last(st), "look here"));
    feed(":carol!u@h PRIVMSG #a :me: hey\r\n"), assert(has(last(c.home), "[ex/#a]"));
    feed(":carol!u@h PRIVMSG me :me: psst\r\n"), assert(has(last(c.home), "[ex/carol]") && has(last(c.home), "psst"));
    c.close(c.find(s, "carol")), c.select(b);

    // /markall tells the server where it keeps read markers, once for each tab with news
    s->caps.insert("draft/read-marker"), s->caps.insert("labeled-response"), c.select(two), sent();
    feed(":carol!u@h PRIVMSG #a :news\r\n"), assert(b->activity);
    c.exec(two, "/markall"), o = sent();
    assert(!b->activity && !b->unread && o.find("MARKREAD #a timestamp=") == 0 && !has(o, "@label") && !has(o.substr(1), "MARKREAD"));
    feed(":carol!u@h PRIVMSG #a :more\r\n"), b->read_sent = 0, key("\x12"), assert(!b->activity && has(sent(), "MARKREAD #a "));
    s->caps.erase("draft/read-marker"), s->caps.erase("labeled-response"), c.select(b);
    c.exec(b, "/bug"), assert(has(last(b), ISEKUR_VERSION) && sent().empty());

    // the bouncer's clients don't hear who you ignore; joins they do. A passive one isn't you being there
    auto p = std::make_shared<BncClient>();
    p->on = true, p->net = "ex", p->user = "u", p->ip = "10.0.0.9", c.bnc_add(p);
    auto heard = [&] { std::string r; for (auto& l : p->out) r += l + "\n"; p->out.clear(), p->out_bytes = 0; return r; };
    c.exec(b, "/ignore troll"), heard();
    const char* noise = ":troll!t@h PRIVMSG #a :spam\r\n:troll!t@h NOTICE me :spam\r\n:troll!t@h INVITE me #spam\r\n:troll!t@h PART #a\r\n:carol!c@h PRIVMSG #a :after\r\n";
    feed(noise), o = heard(), assert(!has(o, "spam") && has(o, ":troll!t@h PART #a\n") && has(o, ":after"));
    c.exec(c.home, "/set bnc.ignore off"), feed(noise), assert(has(heard(), "PRIVMSG #a :spam")), c.exec(c.home, "/set bnc.ignore on");
    n = b->lines.size(), feed("@+typing=active :troll!t@h TAGMSG #a\r\n"), assert(!b->typing.count("troll") && b->lines.size() == n);
    c.exec(b, "/unignore troll"), sent(), heard();
    c.bnc_line(*p, "CAP REQ :causal.agency/passive"), assert(has(heard(), "ACK :causal.agency/passive") && p->passive());
    c.exec(c.home, "/set bnc.enabled on"), c.exec(c.home, "/bnc"), assert(has(last(c.home), "10.0.0.9  ex as u (passive)"));
    c.spoke = false, c.bnc_line(*p, "PRIVMSG #a :a robot's"), assert(!c.spoke);
    c.bnc_line(*p, "CAP REQ :-causal.agency/passive"), c.bnc_line(*p, "PRIVMSG #a :mine"), assert(!p->passive() && c.spoke);
    c.bnc_drop(p->id), sent();

    // bouncer_passive, bouncer_ignores: asked for only when on. soju has no avatars, and its blocked nicks are its /ignore list
    c.cfg["server.ex"]["bouncer_passive"] = "on", feed(":x CAP me NEW :causal.agency/passive\r\n"), assert(sent() == "CAP REQ :causal.agency/passive\r\n");
    s->caps_ls.insert("soju.im/bouncer-networks");
    const char* offer = ":x CAP me NEW :draft/metadata-2=max-keys=0\r\n";
    feed(offer), assert(sent().empty());
    c.cfg["server.ex"]["bouncer_ignores"] = "on", feed(offer), assert(sent() == "CAP REQ :draft/metadata-2\r\n");
    feed(":x CAP me ACK :draft/metadata-2\r\n"), assert(sent() == "METADATA * SUB soju.im/blocked\r\n" && !s->has_avatars());
    n = c.home->lines.size();
    feed(":x METADATA Troll soju.im/blocked * 1\r\n:x METADATA pal soju.im/blocked * 0\r\n:x METADATA pal soju.im/muted * 1\r\n");
    assert(!s->blocks && c.ignored(s, "troll!u@h") && !c.ignored(s, "pal!u@h"));
    c.exec(b, "/ignore early"), assert(sent().empty() && has(c.opt("server.ex", "ignore"), "early")), c.exec(b, "/unignore early");  // not subscribed yet: the board's own list
    n = c.home->lines.size(), feed(":x 770 * soju.im/blocked\r\n"), assert(s->blocks && c.home->lines.size() == n);
    c.exec(b, "/ignore spammer"), assert(sent() == "METADATA spammer SET soju.im/blocked 1\r\n" && c.opt("server.ex", "ignore").empty() && !c.ignored(s, "spammer!u@h"));
    feed(":x 761 * spammer soju.im/blocked * 1\r\n:x METADATA spammer soju.im/blocked * 1\r\n");
    assert(c.ignored(s, "Spammer!u@h") && last(c.home).rfind("Ignoring spammer on ex (kept by the bouncer", 0) == 0);
    n = b->lines.size(), feed(":spammer!u@h PRIVMSG #a :buy\r\n"), assert(b->lines.size() == n);
    c.exec(b, "/ignore spammer!*@*"), assert(sent().empty() && last(b) == "spammer is ignored on ex already, by the bouncer");
    c.exec(b, "/ignore"), assert(last(b) == "Ignoring on ex, kept by the bouncer: spammer troll");
    for (const char* l : {"/ignore *!*@bad.host", "/ignore -p quiet", "/ignore -u2h later", "/ignore b*t"}) c.exec(b, l);  // masks, types and times stay here
    assert(sent().empty() && split(c.opt("server.ex", "ignore"), ' ').size() == 4);
    c.cfg["server.ex"]["ignore"] = "spammer!*@*,x", assert(!c.ignored(s, "spammer!u@h"));  // an exception here wins
    c.cfg["server.ex"]["ignore"] = "spammer!*@*", c.exec(b, "/unignore spammer");  // on both lists: off both
    assert(sent() == "METADATA spammer SET soju.im/blocked 0\r\n" && c.opt("server.ex", "ignore").empty());
    feed(":x METADATA spammer soju.im/blocked * 0\r\n"), assert(!c.ignored(s, "spammer!u@h") && last(c.home).rfind("No longer ignoring spammer on ex", 0) == 0);
    c.exec(b, "/unignore spammer"), assert(sent().empty() && has(last(b), "is not ignored on ex"));
    c.exec(b, "/avatar"), assert(sent().empty() && last(b) == "ex has no avatars");
    feed(":x CAP me DEL :draft/metadata-2\r\n"), assert(!s->blocks && s->blocked.empty());
}

int main(int, char** argv) {
    std::ifstream f(argv[1]);
    std::string themes((std::istreambuf_iterator<char>(f)), {});
    themes_blob = themes;
    for (auto& n : theme_names()) { Theme t; assert(load_theme(n, t) && !t.el.empty()); }
    assert(theme_names().size() == 48);
    shortcuts(), audit(), avatars(), since_063();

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
    assert(c.opt("server.ex", "autojoin") == "#auto,#key secret");  // already in: unchanged
    feed(":me_!u@h JOIN #new\r\n"), assert(c.opt("server.ex", "autojoin") == "#auto,#key secret,#new");  // autojoin_sync
    c.exec(c.find(s, "#new"), "/part"), feed(":me_!u@h PART #new\r\n"), assert(c.opt("server.ex", "autojoin") == "#auto,#key secret");
    {  // /autojoin auto: this network only; on puts the open channels in
        c.exec(s->status, "/autojoin auto off"), assert(c.opt("server.ex", "autojoin_sync") == "off");
        feed(":me_!u@h JOIN #sy\r\n"), assert(c.opt("server.ex", "autojoin") == "#auto,#key secret");
        c.exec(s->status, "/autojoin auto on"), assert(c.opt("server.ex", "autojoin") == "#auto,#key secret,#sy");
        c.exec(c.find(s, "#sy"), "/part"), feed(":me_!u@h PART #sy\r\n"), assert(c.opt("server.ex", "autojoin") == "#auto,#key secret");
        c.cfg["server.ex"].erase("autojoin_sync"), c.take(s);
    }
    c.exec(c.home, "/autojoin add #x"), assert(c.home->lines.back().kind == LK::ERROR);  // the console has no network
    c.exec(s->status, "/autojoin add #x k1"), c.exec(s->status, "/autojoin add #X"), assert(c.opt("server.ex", "autojoin") == "#auto,#key secret,#x k1");
    c.exec(s->status, "/autojoin del #x"), c.exec(s->status, "/autojoin del #x"), assert(s->status->lines.back().kind == LK::ERROR);
    c.exec(s->status, "/autojoin snap here"), assert(c.opt("server.ex", "autojoin") == "#auto");  // only #auto is joined now
    c.exec(s->status, "/set server.ex.autojoin #auto,#key secret"), clock += 60000, c.take(s);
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
    c.home->lines.front().ts = 5;  // printed before NTP; the first tick gives it its time
    clock += 1000, c.tick(), assert(c.clock_ok && c.home->lines.front().ts > 1700000000);
    Tui t(c);
    for (auto [w, h] : {std::pair<int, int>{100, 30}, {20, 6}, {60, 10}, {0, 0}, {9999, 9999}}) {
        t.resize(w, h);
        std::string o = t.render();
        assert(!has(o, "]0;") || !has(o, "\x1b]")), assert(!has(o, "\x9b")), assert(t.render().empty());
    }
    for (int i = 0; i < 200; i++) feed(":x!u@h PRIVMSG #auto :" + std::string(i * 3 % 450, "a 中"[i % 5 ? 0 : 1]) + "中文 line\r\n");
    c.select(b), t.resize(100, 30), t.render();
    t.input("\x1b[5~", 4), assert(has(t.render(), "-- MORE --"));
    t.input("\x1b[6~", 4), t.render();
    t.input("ro\thi \xc3", 7), t.input("\xa9\x7f", 2);
    clock += 60000, c.take(s);
    t.input("\r", 1);
    assert(all(c.take(s)) == "PRIVMSG #auto :rob: hi \r\n");
    {  // the mouse: on by default; a click on a tab opens it, the wheel scrolls; suggestions while typing a command
        std::string o = t.render();
        t.input("\x1b[<64;50;10M", 12), assert(has(t.render(), "-- MORE --"));
        t.input("\x1b[<65;50;10M", 12), t.render();
        Buffer* first = c.bufs[0].get();
        t.input("\x1b[<0;3;2M", 9), assert(c.active == first);
        t.input("\x1b[<0;3;2m", 9), c.select(b);
        t.input("/upd", 4), t.resize(100, 30), assert(has(plain(t.render()), "/update [status"));
        t.input("\x15/set general.mou", 17), t.resize(100, 30), assert(has(plain(t.render()), "general.mouse = on"));
        t.input("\t", 1), t.input("off\r", 4), assert(!c.on("general", "mouse") && has(t.render(), "\x1b[?1000l"));
        t.input("\x1b[<0;3;2M", 9);  // the terminal's own now: ignored all the same
        c.exec(b, "/set general.mouse on");
        size_t from = b->lines.size();
        c.exec(b, "/keys");
        std::string kl;
        for (size_t i = from; i < b->lines.size(); i++) kl += b->lines[i].text + "\n";
        assert(has(kl, "the wheel scrolls") && has(kl, "Ctrl+N / Alt+↓  next tab  [next_tab]"));
    }
    {  // keys: the full iSekur's keymap, /keys set|add|default, two-key combos, the webchat's copy
        c.select(b);
        Buffer* was = c.active;
        t.input("\x0e", 1), assert(c.active != was);  // Ctrl+N
        t.input("\x10", 1), assert(c.active == was);  // Ctrl+P
        t.input("\x1b[1;3C", 6), assert(c.active->type == BT::STATUS || !c.active->srv);  // Alt+Right: a server or the console
        c.select(b);
        c.exec(b, "/keys set close_tab M-q"), assert(c.keymap()["M-q"] == "close_tab" && !c.keymap().count("C-w"));
        assert(has(c.web_keys(), "\"M-q\":\"close_tab\"") && has(c.web_keys(), "\"close_tab\"]"));
        c.exec(b, "/keys add close_tab F9"), assert(!c.keymap().count("C-w") && c.keymap()["F9"] == "close_tab" && c.keymap()["M-q"] == "close_tab");
        c.exec(b, "/keys set next_tab M-q"), assert(c.keymap()["M-q"] == "next_tab" && c.opt("keys", "close_tab") == "F9");  // taken from close_tab
        c.exec(b, "/keys default close_tab"), c.exec(b, "/keys add close_tab F9"), assert(c.keymap()["C-w"] == "close_tab" && c.keymap()["F9"] == "close_tab");  // add to the defaults
        c.exec(b, "/keys default close_tab"), c.exec(b, "/keys default next_tab"), assert(!c.cfg.count("keys") || c.cfg["keys"].empty());
        c.exec(b, "/keys set next_tab q"), assert(has(b->lines.back().text, "can't be bound on its own"));
        c.exec(b, "/keys set nope M-q"), assert(has(b->lines.back().text, "No action nope"));
        c.exec(b, "/keys set next_tab C-b>n"), was = c.active;
        t.input("\x02n", 2), assert(c.active != was);  // Ctrl+B then N
        c.select(b), t.input("\x02x", 2), t.resize(100, 30), assert(c.active == b && has(t.render(), "Ctrl+B then X isn't bound"));
        c.exec(b, "/keys default next_tab");
        t.input("\x15" "a\x02" "b", 4), t.resize(100, 30), assert(has(t.render(), "a\xe2\x90\x82" "b"));  // Ctrl+B in the line: bold, shown as ␂
        t.input("\x15", 1);
    }
    {  // /split: two panes, Alt+O swaps, picking the other's tab swaps, closing it unsplits
        Buffer* home = c.home;
        c.select(b), c.exec(b, "/split 0"), assert(c.split_buf == home);
        t.resize(100, 30);
        std::string o = t.render();
        assert(has(o, "│") && has(o, "iSekur"));
        t.input("\x1b" "o", 2), assert(c.active == home && c.split_buf == b);
        c.select(b), assert(c.split_buf == home);
        c.exec(b, "/split stack"), assert(c.split_mode == 2 && c.split_buf == home);
        t.resize(100, 30), t.render();
        c.exec(b, "/split #auto"), assert(c.home->lines.size() && has(b->lines.back().text, "tab you're in"));
        c.exec(b, "/unsplit"), assert(!c.split_buf && has(home->lines.back().text, "Split closed") && c.flash == "Split closed");
        c.exec(b, "/split nope"), assert(has(b->lines.back().text, "No tab nope"));
        c.exec(b, "/split auto"), c.exec(b, "/split"), assert(c.split_buf && c.split_buf != b);
        Buffer* q = c.open(s, BT::QUERY, "zed");
        c.exec(b, "/split zed"), assert(c.split_buf == q);
        c.close(q), assert(!c.split_buf);
        t.resize(100, 30), t.render();
    }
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

    // autoaway
    clock += 60000, c.tick(), c.take(s), web.clear();
    auto hook = c.cast;
    auto run = [&](int sec) { while (sec--) clock += 1000, c.tick(); return all(c.take(s)); };
    c.cast = nullptr;
    {
        int left = c.screens.exchange(0);
        c.exec(c.home, "/set autoaway.enabled on");
        assert(!has(run(20), "AWAY")), assert(has(run(20), "AWAY :Not here right now\r\n"));
        feed(":x 306 me_ :away\r\n"), assert(s->away && !has(run(5), "AWAY"));
        c.screens = 1, c.poke(), assert(!has(run(5), "AWAY"));  // here again, clicking around: still away
        auto typed = [&](const char* l) { c.web_input("{\"t\":\"input\",\"buf\":" + std::to_string(b->id) + ",\"text\":\"" + l + "\"}"); return run(2); };
        assert(!has(typed("/set autoaway.grace 30"), "AWAY\r\n") && !has(typed("/help"), "AWAY\r\n"));  // settings and looking around send nothing
        assert(has(typed("hi"), "AWAY\r\n"));  // until you send something
        feed(":x 305 me_ :back\r\n");
        c.cast = nullptr, c.screens = 0;
        assert(has(run(40), "AWAY :Not here right now\r\n"));
        feed(":x 306 me_ :away\r\n");
        auto ph = std::make_shared<BncClient>();  // a bouncer client: attaching isn't sending, its message is
        ph->on = true, ph->net = s->name;
        int id = c.bnc_add(ph);
        assert(!has(run(5), "AWAY"));
        c.bnc_line(*ph, "PRIVMSG bob :\1VERSION x\1"), assert(!has(run(5), "AWAY\r\n"));  // its own CTCP reply doesn't count
        c.bnc_line(*ph, "PRIVMSG bob :from the phone"), assert(has(run(5), "AWAY\r\n"));
        feed(":x 305 me_ :back\r\n");
        assert(!has(run(40), "AWAY"));  // still on the bouncer: not away again
        c.bnc_drop(id);
        clock += 60000, c.exec(b, "/away mine"), feed(":x 306 me_ :away\r\n");
        assert(has(run(5), "AWAY :mine") && !has(run(5), "AWAY"));  // yours is left alone
        feed(":x 305 me_ :back\r\n"), c.exec(c.home, "/set autoaway.enabled off"), c.screens = left;
    }
    c.cast = hook;

    // previews
    assert(public_ip(0x08080808) && !public_ip(0x7F000001) && !public_ip(0xC0A80151) && !public_ip(0x0A000001) && !public_ip(0xAC1F0001) && !public_ip(0xA9FEA9FE) && !public_ip(0) && !public_ip(0xFFFFFFFF) && public_ip(0xAC200001));
    for (const char* x : {"http://a.b/", "https://u@a.b/", "https://a.b:22/", "https://[::1]/", "https:///x", "https://a.b\\@c/"}) assert(url_host(x) == (strstr(x, "\\") ? "a.b" : ""));
    assert(url_join("https://a.b/c/d?e/f", "x.png") == "https://a.b/c/x.png" && url_join("https://a.b", "/x") == "https://a.b/x" && url_join("https://a.b/", "//c.d/x") == "https://c.d/x");
    assert(url_join("https://a.b/", "javascript:x").empty() && url_join("https://a.b/", "http://a.b/").empty() && url_join("https://a.b/", "data:x").empty());
    std::vector<Fetch> jobs;
    c.fetch = [&](const Fetch& f) { jobs.push_back(f); };
    feed(":r!u@h PRIVMSG #auto :https://no.example/\r\n"), assert(jobs.empty());
    c.exec(c.home, "/set preview.enabled on");
    feed(":r!u@h PRIVMSG #auto :see (http://a.example/x), www.b.example and https://c.example/p.PNG?1 https://d.example https://youtu.be/q\r\n");
    assert(jobs.size() == 2 && jobs[0].url == "https://a.example/x" && jobs[1].url == "https://www.b.example" && has(b->lines.back().more().em, "\"image\""));
    Fetch pg = jobs[0];
    pg.status = 200, pg.type = "text/html", pg.body = "<html><HEAD><title>no</title><meta name=x content='>'><meta property=\"og:title\" content=\"A &amp; B > C &#x1b;[31m\"><meta content='/i.png' property='og:image'></head>";
    web.clear(), c.fetched(pg);
    assert(has(all(web), "\"title\":\"A & B > C [31m\"") && has(all(web), "https://a.example/i.png"));
    for (const char* x : {"", "<title>", "<title></title>", "<meta", "<meta name=", "<meta name=\"", "<title>&#;&#x;&;&</title>", "<meta content"}) pg.body = x, c.fetched(pg);
    pg.id = 999999, c.fetched(pg), pg.buf = 999, c.fetched(pg);
    c.select(b), t.resize(100, 30), assert(has(t.render(), "a.example · A & B > C"));
    c.exec(c.home, "/set preview.enabled on"), c.exec(c.home, "/set preview.ignore a.example"), jobs.clear();  // ignore: a domain and its sub-domains
    feed(":r!u@h PRIVMSG #auto :https://x.a.example/q https://z.example/\r\n"), assert(jobs.size() == 1 && jobs[0].url == "https://z.example/");
    c.exec(c.home, "/set preview.links off"), jobs.clear(), feed(":r!u@h PRIVMSG #auto :https://z.example/\r\n"), assert(jobs.empty());
    c.exec(c.home, "/set preview.links on"), c.cfg["preview"].erase("ignore");
    c.exec(c.home, "/set preview.enabled off");

    // twilight: Berlin, 21 June 2026: the sun sets at 21:33 and rises at 4:43 (CEST)
    assert(std::abs(sun_altitude(1782070380, 52.52, 13.40) + 0.83) < 0.5 && std::abs(sun_altitude(1782009780, 52.52, 13.40) + 0.83) < 0.5);
    assert(sun_altitude(1782039600, 52.52, 13.40) > 55 && sun_altitude(1782039600, -33.9, 151.2) < -20);
    c.exec(c.home, "/set twilight.location 52.52,13.40");
    assert(c.night(1782039600) == 0 && c.night(1782086400) > 0.95 && c.night(1782070380) > 0.4 && c.night(1782070380) < 0.6);
    for (const char* x : {"/set twilight.location 99,1", "/set twilight.location Berlin", "/set twilight.start 25:00", "/set twilight.night 10", "/set twilight.mode x"}) c.exec(c.home, x), assert(c.home->lines.back().kind == LK::ERROR);
    c.exec(c.home, "/set twilight.mode always"), c.exec(c.home, "/set twilight.enabled on");
    web.clear(), run(40), assert(c.tint[0] > 0.99f && c.tint[2] < 0.6f && has(all(web), "\"tint\":["));
    assert(!t.render().empty()), web.clear(), run(5), assert(!has(all(web), "\"theme\""));  // settled: quiet
    c.exec(c.home, "/twilight off"), run(40), assert(!c.tinted());
    c.exec(c.home, "/set twilight.enabled off");

    // screensavers
    for (const char* k : {"matrix", "particles", "stars"}) {
        c.exec(c.home, std::string("/screensaver ") + k), assert(c.saver == k);
        c.web_input("{\"t\":\"ssize\",\"w\":9999,\"h\":0}"), c.web_input("{\"t\":\"ssize\",\"w\":80,\"h\":24}");
        for (int i = 0; i < 300; i++) { clock += 100, c.tick(); if (i % 97 == 0) t.resize(20 + i, 6 + i / 10); std::string o = t.render(); assert(!o.empty() || !*k); }
        t.input("x", 1), assert(c.saver.empty() && has(t.render(), "?25h"));
    }
    c.exec(c.home, "/set screensaver.idle 1"), run(70), assert(c.saver.empty());  // not on yet
    c.exec(c.home, "/plugin enable screensaver"), run(70), assert(!c.saver.empty());
    c.web_input("{\"t\":\"wake\",\"move\":1}"), assert(c.saver.empty());
    c.exec(c.home, "/set screensaver.idle 0");

    // time zones by name, and /plugin with its window
    assert(tz_rule("Europe/Berlin") == "CET-1CEST,M3.5.0,M10.5.0/3" && tz_rule("berlin") == tz_rule("Europe/Berlin") && tz_rule("buenos aires") == "<-03>3" && tz_rule("UTC") == "UTC0");
    assert(tz_rule("CET-1CEST,M3.5.0,M10.5.0/3") != "" && tz_rule("<+0530>-5:30") != "" && tz_rule("Atlantis").empty() && tz_rule("").empty() && tz_rule("EST").empty() && tz_rule("x;rm").empty());
    c.exec(c.home, "/set timezone Narnia"), assert(c.home->lines.back().kind == LK::ERROR);
    c.exec(c.home, "/set timezone Berlin"), assert(c.opt("general", "timezone") == "Berlin");
    c.exec(c.home, "/plugin set autoaway idle 5"), assert(c.opt("autoaway", "idle") == "5");
    c.exec(c.home, "/plugin set autoaway idle x"), assert(c.home->lines.back().kind == LK::ERROR && c.opt("autoaway", "idle") == "5");
    c.exec(c.home, "/plugin set autoaway idle"), assert(c.opt("autoaway", "idle") == "0");
    for (const char* x : {"/plugin install foo", "/plugin enable foo", "/plugin set", "/plugin set foo k v", "/plugin autoaway x", "/plugin zzz"}) c.exec(c.home, x), assert(c.home->lines.back().kind == LK::ERROR);
    c.exec(c.home, "/plugin twilight preview"), assert(c.tw_preview > 0);
    std::string pj = all(c.web_input("{\"t\":\"plugins\",\"buf\":1}"));
    assert(has(pj, "\"name\":\"twilight\"") && has(pj, "\"actions\":[[\"Preview\",\"/plugin twilight preview\"]") && has(pj, "\"state\":\"on\""));
    js << pj << "\n";
    {
        Tui p(c);
        p.resize(90, 30), p.render();
        p.input("/plugin\r", 8);
        std::string o = p.render();
        assert(has(o, "Plugins") && has(o, "twilight") && !has(o, "?25h"));
        bool was = c.on("autosort", "enabled");
        p.input("\x1b[B ", 4), p.render(), assert(c.on("autosort", "enabled") != was);  // Space on the second one (A to Z)
        p.input(" ", 1), assert(c.on("autosort", "enabled") == was);
        p.input("\x1b[B\x1b[B\x1b[B\x1b[B\x1b[B\x1b[B\x1b[B\x1b[B\x1b[B\x1b[B\x1b[B\x1b[B\r", 37), assert(has(p.render(), "Preview"));  // twilight's own page, the last
        p.input("\x1b[B\r", 4), assert(c.opt("twilight", "mode") == "sun");  // a list goes round: always, then sun
        p.input("\x1b[B\r\x15", 5), p.input("48.85,2.35\r", 11), assert(c.opt("twilight", "location") == "48.85,2.35");
        p.input("\r\x15", 2), p.input("nowhere\r", 8), assert(c.opt("twilight", "location") == "48.85,2.35" && has(p.render(), "latitude,longitude"));
        p.input("\x1b[3~", 4), assert(c.opt("twilight", "location").empty());
        p.input("\r\xc3", 2), p.input("\xa9\x1b", 2), p.render();  // an edit with é, then Esc cancels it
        assert(c.opt("twilight", "location").empty());
        for (auto [w, h] : {std::pair<int, int>{20, 6}, {300, 120}, {33, 9}}) p.resize(w, h), p.render();
        p.input("\x1b", 1), p.input("\x1b", 1), assert(p.render().find("?25h") != std::string::npos);  // back, closed
        p.input("/plugin enable autoaway\r", 24), assert(c.on("autoaway", "enabled") && has(p.render(), "autoaway"));
        p.input("\x03", 1), p.render(), c.exec(c.home, "/plugin disable autoaway");
    }
    // eventshidemgr
    c.select(b), c.exec(c.home, "/plugin enable eventshidemgr"), c.exec(c.home, "/plugin set eventshidemgr names on");
    feed(":a1!u@h JOIN #auto\r\n:a2!u@h JOIN #auto\r\n:a1!u@h PART #auto\r\n:a3!u@h NICK a4\r\n");
    t.resize(120, 30);
    std::string fr = t.render();
    assert(has(fr, "⇄ 1 left (a1), 2 joined (a1, a2)") && !has(fr, "a2 (u@h) has joined") && has(c.web_buf(b, false), "\"ef\":"));
    feed(":a5!u@h JOIN #auto\r\n:a5!u@h PRIVMSG #auto :hi\r\n:a6!u@h JOIN #auto\r\n");  // a message ends a run; a lone event stays a line
    fr = t.render();
    assert(has(fr, "a6 has joined") || has(fr, "a6"));
    t.input("\x1b" "e", 2), assert(has(t.render(), "a2 (u@h) has joined"));
    t.input("\x1b" "e", 2), c.exec(c.home, "/plugin disable eventshidemgr"), assert(!has(c.web_buf(b, false), "\"ef\":"));

    // /wifi and /login: the console's and the setup page's checks
    {
        int applied = 0;
        c.wifi_apply = [&] { applied++; };
        c.hash_pw = [](const std::string& p) { return "h:" + p; };
        c.exec(c.home, "/wifi \"My Net\" short"), assert(c.home->lines.back().kind == LK::ERROR && !applied);
        c.exec(c.home, "/wifi \"My Net\" \"long enough\""), assert(applied == 1 && c.cfg["wifi"]["ssid"] == "My Net" && c.cfg["wifi"]["password"] == "long enough");
        c.exec(c.home, "/wifi open-cafe"), assert(applied == 2 && c.cfg["wifi"]["password"].empty());
        assert(c.set_wifi(std::string(33, 'x'), "") != "" && c.login_check("a b", "0123456789") != "" && c.login_check("me", "short") != "");
        c.set_login("me.2", c.hash_pw("0123456789"));
        assert(c.login_check("me.2", "0123456789") == "" && c.cfg["login"]["hash"] == "h:0123456789");
        // SSH keys (ssh-copy-id): kept once, checked by type and key, listed and removed with /login keys
        std::string k1 = "AAAAC3NzaC1lZDI1NTE5AAAAIOn6dV4o1wEXAMPLEkeyEXAMPLEkeyEXAMPLEkey01";
        assert(c.ssh_key_add("ssh-ed25519 " + k1 + " me@laptop, home") == "" && c.ssh_key_add("ssh-ed25519 " + k1 + " again") == "");
        assert(c.ssh_keys().size() == 1 && c.ssh_key_ok("ssh-ed25519", k1) && !c.ssh_key_ok("ssh-rsa", k1) && !c.ssh_key_ok("ssh-ed25519", k1 + "x"));
        assert(c.ssh_key_add("hello world") != "" && c.ssh_key_add("ssh-ed25519 not*base64*but*long*enough*to*pass*the*size") != "");
        c.exec(c.home, "/login keys"), assert(has(c.home->lines[c.home->lines.size() - 2].text, "1. ssh-ed25519 ...") && has(c.home->lines[c.home->lines.size() - 2].text, "me@laptop  home"));
        c.exec(c.home, "/login keys del 2"), assert(c.home->lines.back().kind == LK::ERROR);
        c.exec(c.home, "/login keys del 1"), assert(c.ssh_keys().empty() && c.cfg["login"]["hash"] == "h:0123456789");
        c.exec(c.home, "/wifi scan"), assert(c.home->lines.back().kind == LK::ERROR);  // no scanner
        std::function<void(const std::vector<WifiNet>&)> done;
        c.wifi_scan = [&](std::function<void(const std::vector<WifiNet>&)> d) { done = d; };
        c.exec(b, "/wifi scan");
        done({{"far", -80, false}, {"home", -70, false}, {"", -30, true}, {"home", -40, false}, {"cafe", -60, true}});
        size_t n = b->lines.size();
        assert(has(b->lines[n - 4].text, "-40 dBm  password  home") && has(b->lines[n - 3].text, "-60 dBm  open      cafe") && has(b->lines[n - 2].text, "far"));
        c.exec(c.home, "/set wifi.ap_password 1234"), assert(c.home->lines.back().kind == LK::ERROR);
        // the Settings window's picker: the scan's networks as choices, the one it is on as the default, nothing kept
        std::string seen;
        auto cast0 = c.cast;
        c.cast = [&](const std::string& j) { seen += j; };
        c.from_web = true, c.exec(b, "/set wifi.network (scan)"), c.from_web = false;
        done({{"home", -40, false}, {"cafe", -60, true}});
        assert(has(seen, "[\"wifi\",\"network\",\"\",\"open-cafe\",0,0,[\"open-cafe\",\"(scan)\",\"home\",\"cafe\"]"));
        int was = applied;
        c.exec(b, "/set wifi.network \"\""), c.exec(b, "/set wifi.network"), assert(applied == was && !c.ask_buf);  // Close's undo: nothing
        c.from_web = true, c.exec(b, "/set wifi.network home"), c.from_web = false;
        assert(c.ask_buf == b && c.ask_hidden && c.ask_title == "Wi-Fi" && has(c.ask_info[0], "drop") && has(c.web_buf(b, false), "\"title\":\"Wi-Fi\""));
        c.from_web = true, c.exec(b, "a good password"), c.from_web = false;
        assert(applied == was + 1 && c.cfg["wifi"]["ssid"] == "home" && c.cfg["wifi"]["password"] == "a good password");
        c.exec(b, "/set wifi.network cafe"), assert(c.ask_buf == b && !c.ask_hidden), c.exec(b, "yes");  // open: a yes, no password
        assert(applied == was + 2 && c.cfg["wifi"]["ssid"] == "cafe" && c.cfg["wifi"]["password"].empty());
        c.cast = cast0;
        c.wifi_scan = nullptr, c.wifi_apply = nullptr, c.cfg.erase("login");
    }

    // power saving: the board is told after the value is in
    {
        std::string seen;
        c.power_apply = [&] { seen = c.opt("general", "power_save"); };
        c.exec(c.home, "/set power_save on"), assert(seen == "on");
        {   // the webchat's leaf: told on a change, and to a page that connects
            std::vector<std::string> told;
            auto was = c.cast;
            c.cast = [&](const std::string& m) { told.push_back(m); };
            auto ps = [&](bool on) { for (auto& m : c.web_snapshot()) if (m == std::string("{\"t\":\"ps\",\"on\":") + (on ? "true}" : "false}")) return true; return false; };
            c.exec(c.home, "/set power_save on"), assert(std::count(told.begin(), told.end(), "{\"t\":\"ps\",\"on\":true}") == 1 && ps(true) && !ps(false));
            c.exec(c.home, "/set power_save off"), assert(std::count(told.begin(), told.end(), "{\"t\":\"ps\",\"on\":false}") == 1 && ps(false));
            c.cast = was;
            assert(std::is_sorted(PLUGINS.begin(), PLUGINS.end(), [](const Plugin& a, const Plugin& b) { return strcmp(a.name, b.name) < 0; }));  // the plugin list: A to Z
        }
        c.exec(c.home, "/set power_save off"), assert(seen == "off");
        c.power_apply = nullptr;
    }
    // ports
    c.exec(c.home, "/set web.port 22"), assert(c.home->lines.back().kind == LK::ERROR);  // SSH has it
    c.exec(c.home, "/set ssh.port 70000"), assert(c.home->lines.back().kind == LK::ERROR);
    c.exec(c.home, "/set web.port 8443"), assert(c.opt("web", "port") == "8443");
    c.exec(c.home, "/set web.port 443");

    // the bouncer: a client logs in, gets #auto and its lines, and talks through the board
    {
        auto out = [](BncClient& x) { std::string o; for (auto& l : x.out) o += l + "\n"; x.out.clear(), x.out_bytes = 0; return o; };
        auto nopass = std::make_shared<BncClient>();
        c.bnc_add(nopass), c.bnc_line(*nopass, "NICK x"), c.bnc_line(*nopass, "USER u 0 * :r");
        assert(nopass->done && !nopass->want_auth && has(out(*nopass), " 464 "));
        auto bc = std::make_shared<BncClient>(), other = std::make_shared<BncClient>();
        bc->ip = "1.2.3.4";
        c.bnc_add(bc);
        for (auto l : {"CAP LS 302", "PASS :tester/ex:pw word", "NICK x", "USER u 0 * :r"}) c.bnc_line(*bc, l);
        assert(!bc->want_auth);  // CAP still open
        c.bnc_line(*bc, "CAP REQ :server-time"), c.bnc_line(*bc, "CAP END");
        assert(bc->want_auth && bc->user == "tester" && bc->net == "ex" && bc->pass == "pw word" && bc->cap_time);
        c.bnc_login(*bc, true);
        std::string o = out(*bc);
        assert(bc->on && bc->pass.empty() && has(o, ":isekur 001 me_ ") && has(o, ":x NICK :me_") && has(o, ":me_!isekur@isekur JOIN #auto") && has(o, " 366 me_ #auto"));
        assert(has(o, "@time=20") && has(o, " PRIVMSG #auto :"));  // the replay, with its times
        for (auto l : {"PASS tester:pw", "NICK y", "USER u 0 * :r"}) c.bnc_line(*other, l);
        c.bnc_add(other), c.bnc_login(*other, true), out(*other);
        clock += 60000, c.take(s);
        feed(":bob!u@h PRIVMSG #auto :hello bnc\r\n");
        assert(out(*bc) == ":bob!u@h PRIVMSG #auto :hello bnc\n");
        feed("@time=2026-12-15T07:00:00.000Z :bob!u@h PRIVMSG #auto :timed\r\n");
        assert(out(*bc) == "@time=2026-12-15T07:00:00.000Z :bob!u@h PRIVMSG #auto :timed\n" && out(*other) == ":bob!u@h PRIVMSG #auto :hello bnc\n:bob!u@h PRIVMSG #auto :timed\n");
        feed("PING :x\r\n"), assert(out(*bc).empty());  // the board's own
        clock += 60000, c.take(s);
        c.bnc_line(*bc, "PRIVMSG #auto :from a client"), clock += 60000;
        assert(all(c.take(s)) == "PRIVMSG #auto :from a client\r\n" && b->lines.back().self && b->lines.back().text == "from a client");
        assert(out(*bc).empty() && out(*other) == ":me_!isekur@isekur PRIVMSG #auto :from a client\n");  // not back to the one who said it
        c.bnc_line(*bc, "PRIVMSG #auto :\1ACTION waves\1"), clock += 60000;
        assert(all(c.take(s)) == "PRIVMSG #auto :\1ACTION waves\1\r\n" && b->lines.back().kind == LK::ACTION);
        c.bnc_line(*bc, "WHOIS bob"), c.bnc_line(*bc, "PING :t"), clock += 60000;
        assert(all(c.take(s)) == "WHOIS bob\r\n" && out(*bc) == ":isekur PONG isekur :t\n");
        auto bad = std::make_shared<BncClient>();
        for (auto l : {"PASS tester/nope:pw", "NICK z", "USER u 0 * :r"}) c.bnc_line(*bad, l);
        c.bnc_add(bad), c.bnc_login(*bad, true), assert(bad->done && has(out(*bad), "No network called nope"));
        auto wrong = std::make_shared<BncClient>();
        for (auto l : {"PASS tester:no", "NICK w", "USER u 0 * :r"}) c.bnc_line(*wrong, l);
        c.bnc_add(wrong), c.bnc_login(*wrong, false), assert(wrong->done && !wrong->on && has(out(*wrong), "Wrong user"));
        // echo-message: a line shows when it comes back, and its bouncer client doesn't get it twice
        s->caps.insert("echo-message"), out(*other), out(*bc);
        long long had = b->added;  // lines.size() stops at the scrollback
        c.bnc_line(*bc, "PRIVMSG #auto :echoed"), clock += 60000;
        assert(all(c.take(s)) == "PRIVMSG #auto :echoed\r\n" && b->added == had && out(*other).empty());
        feed(":me_!u@h PRIVMSG #auto :echoed\r\n");
        assert(b->added == had + 1 && b->lines.back().self && out(*bc).empty() && out(*other) == ":me_!u@h PRIVMSG #auto :echoed\n");
        feed(":me_!u@h PRIVMSG #auto :from elsewhere\r\n");  // from a client of the upstream bouncer: everyone gets it
        assert(out(*bc) == ":me_!u@h PRIVMSG #auto :from elsewhere\n" && b->lines.back().self);
        s->caps.erase("echo-message");
        // extended-join, userhost-in-names, invite-notify: each client gets them as it asked for them
        other->caps.insert("multi-prefix"), other->caps.insert("extended-join"), other->caps.insert("userhost-in-names"), other->caps.insert("invite-notify"), out(*bc), out(*other);
        s->caps.insert("extended-join"), s->caps.insert("userhost-in-names"), s->caps.insert("invite-notify");
        feed(":kimj!ku@kh.example JOIN #auto kimacct :Kim Real\r\n");
        assert(out(*bc) == ":kimj!ku@kh.example JOIN #auto\n" && out(*other) == ":kimj!ku@kh.example JOIN #auto kimacct :Kim Real\n");
        feed(":x 353 me_ = #zz :~@kim!ku@kh.example zed!z@zh\r\n");
        assert(out(*bc) == ":x 353 me_ = #zz :~kim zed\n" && out(*other) == ":x 353 me_ = #zz :~@kim!ku@kh.example zed!z@zh\n");
        feed(":bob!u@h INVITE zed #auto\r\n"), assert(out(*bc).empty() && out(*other) == ":bob!u@h INVITE zed #auto\n");
        s->caps.erase("extended-join"), s->caps.erase("userhost-in-names"), s->caps.erase("invite-notify");
        // SASL PLAIN, echo-message, CHATHISTORY, cap-gated events
        auto v3 = std::make_shared<BncClient>();
        c.bnc_add(v3);
        c.bnc_line(*v3, "CAP LS 302"), assert(has(out(*v3), "sasl=PLAIN") );
        c.bnc_line(*v3, "CAP REQ :sasl server-time echo-message batch draft/chathistory away-notify");
        assert(has(out(*v3), "ACK :sasl server-time echo-message batch draft/chathistory away-notify") && v3->cap_time);
        c.bnc_line(*v3, "NICK v"), c.bnc_line(*v3, "USER u 0 * :r"), c.bnc_line(*v3, "AUTHENTICATE PLAIN"), assert(out(*v3) == "AUTHENTICATE +\n");
        c.bnc_line(*v3, "AUTHENTICATE " + b64(std::string("\0tester/ex\0pw word", 18)));
        assert(v3->want_auth && v3->user == "tester" && v3->net == "ex" && v3->pass == "pw word");
        c.bnc_login(*v3, false), assert(!v3->done && has(out(*v3), " 904 "));  // a wrong one: may try again
        c.bnc_line(*v3, "AUTHENTICATE PLAIN"), c.bnc_line(*v3, "AUTHENTICATE " + b64(std::string("\0tester/ex\0pw word", 18))), out(*v3);
        c.bnc_login(*v3, true), assert(v3->authed && !v3->on && has(out(*v3), " 903 "));
        c.bnc_line(*v3, "CAP END"), assert(v3->on);
        std::string burst = out(*v3);
        assert(has(burst, " 001 ") && has(burst, "CHATHISTORY=") && has(burst, "JOIN #auto") && !has(burst, "PRIVMSG #auto"));  // it asks for history itself
        c.bnc_line(*v3, "CHATHISTORY LATEST #auto * 2");
        std::string h = out(*v3);
        assert(has(h, "BATCH +h") && has(h, "chathistory #auto") && has(h, "@batch=h") && has(h, ";time=") && has(h, "BATCH -h"));
        assert(std::count(h.begin(), h.end(), '\n') == 4);  // the batch and 2 lines
        c.bnc_line(*v3, "CHATHISTORY BEFORE #auto timestamp=2000-01-01T00:00:00.000Z 10"), h = out(*v3), assert(std::count(h.begin(), h.end(), '\n') == 2);  // nothing that old
        c.bnc_line(*v3, "CHATHISTORY TARGETS timestamp=2000-01-01T00:00:00.000Z timestamp=2100-01-01T00:00:00.000Z 10"), assert(has(out(*v3), "CHATHISTORY TARGETS #auto "));
        clock += 60000, c.take(s);
        c.bnc_line(*v3, "PRIVMSG #auto :mine back"), assert(has(out(*v3), "PRIVMSG #auto :mine back") && has(out(*bc), "PRIVMSG #auto :mine back"));  // echo-message: its own comes back, the others get it as ever
        out(*bc), feed(":carol!u@h AWAY :lunch\r\n");
        assert(has(out(*v3), "AWAY :lunch") && !has(out(*bc), "AWAY"));  // only to who asked
        c.bnc_drop(v3->id), clock += 60000, c.take(s);
        c.bnc_line(*bc, "QUIT :bye"), assert(bc->done);
        for (auto& x : {bc, other, bad, nopass, wrong}) c.bnc_drop(x->id);
        assert(c.bncs.empty());
        c.exec(c.home, "/set bnc.port 22"), assert(c.home->lines.back().kind == LK::ERROR);
    }
    // self-message: what we said from a bouncer's other client goes in its chat, as ours, and gets no CTCP answer
    feed(":me_!u@h PRIVMSG bob :said elsewhere\r\n");
    {
        Buffer* q = c.find(s, "bob");
        assert(q && q->lines.back().self && q->lines.back().text == "said elsewhere" && !c.find(s, "me_"));
        feed(":me_!u@h PRIVMSG carol :\1VERSION\1\r\n"), clock += 60000;
        assert(c.take(s).empty());
    }
    // the smaller commands (cmds.cpp)
    {
        auto last = [](Buffer* x) { return x->lines.back().text; };
        clock += 60000, c.take(s);
        c.exec(b, "/wallops hi all"), assert(all(c.take(s)) == "WALLOPS :hi all\r\n");  // the server's: as typed, the free text after a :
        c.exec(b, "/list *linux*"), assert(all(c.take(s)) == "LIST *linux*\r\n");
        Buffer* ch = c.find(s, "*channels");
        assert(ch && c.active == ch);
        feed(":x 321 me_ Channel :Users Name\r\n:x 322 me_ #small 3 :quiet here\r\n:x 322 me_ #linux 1834 :[+nt] Welcome\r\n:x 322 me_ #mid 120 :talk\r\n");
        assert(ch->lines.size() == 1);  // nothing drawn until the 323
        feed(":x 323 me_ :End of /LIST\r\n");
        auto row = [&](size_t i) { std::string o; mirc_walk(ch->lines[i].text, {}, [&](uint32_t u, const Style&) { utf8_put(o, u); }); return o; };
        assert(has(row(0), "3 channels, 1957 users") && has(row(2), "#linux") && has(row(3), "#mid") && has(row(4), "#small") && ch->lines.size() == 6);
        c.exec(ch, "/list sort name"), assert(has(row(2), "#linux") && has(row(3), "#mid") && has(row(4), "#small") && has(row(1), "Channel \u25BC"));
        c.exec(ch, "/list sort name"), assert(has(row(2), "#small"));  // again: reversed
        c.exec(ch, "talk"), assert(ch->lines.size() == 4 && has(row(2), "#mid") && has(row(0), "matching") && c.take(s).empty());  // typed: a filter
        c.exec(ch, "/list filter"), assert(ch->lines.size() == 6);
        for (int i = 0; i < 3500; i++) feed(":x 322 me_ #c" + std::to_string(i) + " " + std::to_string(i) + " :t\r\n");
        feed(":x 323 me_ :End\r\n");
        assert(s->list.size() <= 3000 && s->list_seen == 3500 && has(row(0), "kept") && has(row(2), "#c3499") && ch->lines.size() <= 1000);
        c.exec(c.home, "/oper x y"), assert(c.home->lines.back().kind == LK::ERROR && c.take(s).empty());
        c.exec(b, "/ignore troll"), assert(c.opt("server.ex", "ignore") == "troll!*@*");
        feed(":troll!u@h PRIVMSG #auto :spam\r\n"), assert(last(b) != "spam");
        c.exec(b, "/unignore troll"), feed(":troll!u@h PRIVMSG #auto :fine\r\n"), assert(last(b) == "fine");
        c.exec(b, "/hilight add ise*"), feed(":x!u@h PRIVMSG #auto :isekur rocks\r\n"), assert(b->lines.back().hilight);
        feed(":x!u@h PRIVMSG #auto :wise words\r\n"), assert(!b->lines.back().hilight);  // whole words
        c.exec(b, "/mute"), feed(":x!u@h PRIVMSG #auto :isekur again\r\n"), assert(!b->lines.back().hilight && c.opt("server.ex", "mute") == "#auto");
        c.exec(b, "/mute off"), c.exec(b, "/hilight del ise*"), assert(c.opt("server.ex", "hilight_words").empty());
        c.exec(b, "/alias hi /msg $1 hello $2- && /me waves"), clock += 60000, c.take(s);
        c.exec(b, "/hi bob there you"), clock += 60000;
        std::string o = all(c.take(s));
        assert(has(o, "PRIVMSG bob :hello there you\r\n") && has(o, "PRIVMSG #auto :\1ACTION waves\1\r\n"));
        c.exec(b, "/alias join /x"), assert(b->lines.back().kind == LK::ERROR);
        c.exec(b, "/alias del hi"), assert(!c.cfg["alias"].count("hi"));
        {  // the webchat's ban window: the list, then a lift in it (the generic 367 lines stay out)
            std::vector<std::string> got;
            auto was = c.cast;
            c.cast = [&](const std::string& j) { got.push_back(j); };
            feed(":x MODE #auto +o me_\r\n"), c.take(s), clock += 60000;
            c.web_input("{\"t\":\"bans\",\"buf\":" + std::to_string(b->id) + ",\"mode\":\"b\"}");
            assert(all(c.take(s)) == "MODE #auto +b\r\n" && has(got.back(), "\"loading\":1"));
            size_t n = b->lines.size();
            feed(":x 367 me_ #auto bad!*@* op!u@h 1700000000\r\n"), feed(":x 368 me_ #auto :End\r\n");
            assert(b->lines.size() == n && has(got.back(), "\"loading\":0") && has(got.back(), "[\"bad!*@*\",\"op!u@h\",1700000000,0]") && has(got.back(), "\"can\":1"));
            clock += 60000, c.web_input("{\"t\":\"bans\",\"buf\":" + std::to_string(b->id) + ",\"mode\":\"b\",\"op\":\"del\",\"mask\":\"bad!*@*\"}");
            assert(has(all(c.take(s)), "MODE #auto -b bad!*@*\r\n"));
            feed(":x 368 me_ #auto :End\r\n"), assert(has(got.back(), "\"v\":[]"));
            c.cast = was;
        }
        {  // a join's replies and /names, as iSekur shows them
            c.select(b);
            feed(":x 324 me_ #auto +nt\r\n"), assert(last(b) == "Channel #auto modes: [+nt]");
            feed(":x 329 me_ #auto 1700000000\r\n"), assert(has(last(b), "Channel #auto created 2023-11-"));
            feed(":x 333 me_ #auto bob!u@h 1700000000\r\n"), assert(last(b).rfind("Topic set by bob on 2023-11-", 0) == 0 && last(b).size() == strlen("Topic set by bob on 2023-11-14 22:13"));
            feed(":x 221 me_ +iw\r\n"), assert(last(b) == "Your user mode is [+iw]");
            c.exec(b, "/names"), assert(has(b->lines[b->lines.size() - 2].text, "Users in #auto: ") && last(b)[0] == '[');
            assert(has(c.web_lines(b, "lines", b->lines.size() - 1, b->lines.size()), "\"bk\":\"n\""));
            size_t n0 = b->lines.size();
            b->naming = true, c.take(s), clock += 60000, feed(":x 366 me_ #auto :End\r\n"), assert(has(all(c.take(s)), "WHO #auto\r\n"));  // the join's WHO
            assert(b->lines.size() == n0);  // and no table: only /names prints it
            feed(":carol!u@h JOIN #auto\r\n");
            size_t n = b->lines.size();
            feed(":x 352 me_ #auto u h srv carol G :0 Carol\r\n"), feed(":x 315 me_ #auto :End\r\n");
            assert(b->lines.size() == n && b->nicks.count("carol") && b->nicks["carol"].away);
        }
        {  // /whois: collected until its 318, then one line of several rows, as iSekur's
            c.select(b);
            long long n = b->added;  // lines.size() stops at the scrollback
            feed(":x 311 me_ bob ~bob 1.2.3.4 * :Bob B\r\n:x 319 me_ bob :@#c #d\r\n:x 312 me_ bob tantalum.libera.chat :Amsterdam, NL\r\n:x 317 me_ bob 3725 1700000000 :seconds idle, signon time\r\n"
                 ":x 671 me_ bob :is using a secure connection [TLSv1.3]\r\n:x 330 me_ bob bobacc :is logged in as\r\n:x 616 me_ bob :likes tea\r\n");
            assert(b->added == n && s->who.size() > 5);
            feed(":x 318 me_ bob :End of /WHOIS list.\r\n"), assert(b->added == n + 1 && s->whois.empty() && s->who.empty());
            const Line wl = b->lines.back();
            assert(wl.badge_kind == 'w' && has(c.web_line(wl), "\"bk\":\"w\""));
            auto r = split(wl.text, '\n');
            assert(r[0].rfind("╭─ bob ─", 0) == 0 && r[1] == "│ Name       Bob B" && r[2] == "│ Status     ✓ Secure  ✓ Logged in as bobacc" && r[3] == "│ Address    ~bob@1.2.3.4");
            assert(r[4] == "│ Server     tantalum.libera.chat  Amsterdam, NL" && r[5] == "│ Channels   @#c  #d" && r[6] == "│ Idle       1h 2m 5s" && r.back().rfind("╰─", 0) == 0);
            assert(has(wl.text, "│ TLS        TLSv1.3") && has(wl.text, "│ Info       likes tea"));
            feed(":x 312 me_ bob x :y\r\n"), assert(s->who.empty());  // after the end: a plain line again
            c.exec(b, "/grep likes tea"), assert(has(last(b), "│ Info       likes tea") && !has(last(b), "\n"));  // the row that has it, not the block
            // a theme that copies a client words it its way: a row per \n, one with an empty $word left out, one per status and server's word
            auto own = whois_own("%K-%n $nick : %|$name\\nin $channels\\naway $away\\n$server{ ($about)}{ $modes}\\nis $status\\n$info\\n$idle{, on $signon}\\nEnd",
                                 whois_text({{"nick", "Al"}, {"Name", "A \x03" "04%K"}, {"Server", "irc.x  X net"}, {"Channels", "@#a  #b"}, {"Status", "✓ IRC operator  ✓ Secure"}, {"TLS", "TLSv1.3"}, {"Idle", "3s"}, {"Info", "is one\nis two"}}));
            assert((own == std::vector<std::string>{"\x03" "14-\x0f Al : \vA %K", "in @#a #b", "irc.x (X net)", "is an IRC operator", "is using a secure connection [TLSv1.3]", "is one", "is two", "3s", "End"}));
            b->lines.push_back(wl), b->added++, c.ver++;  // the terminal: the frame, whole, at any size; mirc's own rows
            for (auto [w, h] : {std::pair<int, int>{100, 40}, {50, 40}, {30, 40}, {20, 6}}) {
                Tui t2(c);
                t2.resize(w, h);
                std::string o = t2.render();
                if (h == 40) assert(has(o, "╭─ ") && has(o, "╰─") && has(o, w == 30 ? "tantalum.li" : "tantalum.libera.chat") && has(o, "likes tea"));
            }
            Theme keep = c.theme;
            assert(load_theme("mirc", c.theme) && c.theme.formats.count("whois"));
            Tui t3(c);
            t3.resize(100, 40);
            std::string o = t3.render();
            assert(has(o, "bob on @#c #d") && has(o, "bob is using a secure connection [TLSv1.3]") && has(o, "bob End of /WHOIS list.") && !has(o, "╭─"));
            c.theme = keep;
        }
        for (const char* n : {"372", "375", "232", "308", "720", "721"})  // MOTD and rules lines, "- " in front or not
            feed(std::string(":x ") + n + " me_ :  /\\_/\\  art\r\n"), assert(has(last(s->status), "art") && has(c.web_line(s->status->lines.back()), "\"bk\":\"m\""));
        feed(":x 376 me_ :End of /MOTD command.\r\n"), assert(!s->status->lines.back().badge_kind);  // and only those
        {  // the webchat's right clicks: an op's nick menu, the channel tab's
            std::string id = std::to_string(b->id), nm = all(c.web_input("{\"t\":\"menu\",\"buf\":" + id + ",\"nick\":\"x\"}")), tm = all(c.web_input("{\"t\":\"menu\",\"buf\":" + id + "}"));
            assert(has(nm, "[\"Kickban\",\"/kickban x\"]") && has(nm, "[\"Mention\",\"x: \"]") && has(nm, "/ctcp x VERSION"));
            assert(has(tm, "[\"Ban list\",\"/bans\"]") && has(tm, "Remove from autojoin") && has(tm, "?Leave #auto"));
        }
        c.exec(b, "/alias loop /loop"), c.exec(b, "/loop"), c.exec(b, "/alias del loop");  // runs out at depth 5, sent on as LOOP
        clock += 60000, c.take(s);
        assert(s->keep == "me"), s->keep.clear();  // taken at connect, so watched too (keep_nick): out of /notify's way here
        c.exec(b, "/notify add alice"), c.chan_timers(), assert(all(c.take(s)) == "ISON :alice\r\n");
        feed(":x 303 me_ :alice\r\n"), assert(last(s->status) == "alice is online" && has(last(c.home), "alice is online"));
        feed(":x 303 me_ :\r\n"), assert(last(s->status) == "alice went offline");
        feed(":x 005 me_ MONITOR=100 :are supported\r\n"), c.chan_timers(), assert(all(c.take(s)) == "MONITOR + alice\r\n");
        feed(":x 730 me_ :alice!u@h\r\n"), assert(last(s->status) == "alice is online");
        feed(":x 731 me_ :alice\r\n"), assert(last(s->status) == "alice went offline");
        c.exec(b, "/notify del alice"), clock += 60000, c.take(s);
        c.exec(b, "/tempban bad 1 bye"), clock += 60000;
        o = all(c.take(s));
        assert(has(o, "MODE #auto +b bad!*@*\r\n") && has(o, "KICK #auto bad :bye\r\n") && c.tempbans.size() == 1);
        c.tempbans[0].at = 0, c.chan_timers(), assert(all(c.take(s)) == "MODE #auto -b bad!*@*\r\n" && c.tempbans.empty());
        b->nicks = {{"me_", {"me_", "@"}}, {"a", {"a", ""}}, {"b2", {"b2", "+"}}, {"h", {"h", "%"}}};
        c.exec(b, "/massvoice"), assert(all(c.take(s)) == "MODE #auto +vv a h\r\n");
        c.exec(b, "/masskick"), assert(c.take(s).empty() && has(last(b), "kicks 2"));
        c.exec(b, "/topicrotate 5 one | two"), c.chan_timers(), assert(all(c.take(s)) == "TOPIC #auto :one\r\n");
        c.chan_timers(), assert(c.take(s).empty()), clock += 5 * 60000, c.chan_timers(), assert(all(c.take(s)) == "TOPIC #auto :two\r\n");
        c.exec(b, "/topicrotate off"), assert(c.rotates.empty());
        c.exec(b, "/grep rocks"), assert(has(last(b), "isekur rocks") && !c.no_log);
        c.exec(b, "/quiet"), feed(":z!u@h JOIN #auto\r\n"), assert(b->lines.back().kind != LK::JOIN);
        c.exec(b, "/quiet off"), feed(":z!u@h PART #auto\r\n"), assert(b->lines.back().kind == LK::PART);
        c.exec(b, "/rawlog");
        Buffer* raw = c.find(s, "*raw");
        assert(raw && s->raw_id == raw->id && c.active == raw);
        clock += 60000, c.send(s, "PASS secret"), c.take(s), assert(last(raw) == "\xe2\x86\x92 PASS ***");
        feed(":x NOTICE me_ :hi\r\n"), assert(last(raw) == "\xe2\x86\x90 :x NOTICE me_ :hi");
        c.exec(raw, "/close"), feed(":x NOTICE me_ :hi\r\n"), assert(s->raw_id == 0);
        c.exec(b, "/win 0"), assert(c.active == c.home);
        c.exec(c.home, "/servers"), assert(last(c.home) == "ex: irc.example.org:6697 tls, connected as me_");
        c.exec(c.home, "/server"), assert(last(c.home).rfind("Usage: /server", 0) == 0);
        c.exec(c.home, "/sysinfo"), assert(c.home->lines.back().kind == LK::ERROR);  // no board here
        c.sys_part = [](const std::string& p) { return p == "sd" ? std::string() : "P:" + p; };
        c.exec(c.home, "/sysinfo"), assert(last(c.home) == "P:host | P:os | P:cpu | P:load | P:uptime | P:memory | P:flash | P:wifi | P:temp");
        c.exec(c.home, "/sysinfo CPU temp"), assert(last(c.home) == "P:cpu | P:temp");
        c.exec(c.home, "/sysinfo gpu"), assert(c.home->lines.back().kind == LK::ERROR);
        c.exec(c.home, "/sysinfo -say"), assert(c.home->lines.back().kind == LK::ERROR);
        c.exec(c.home, "/set sysinfo.separator \" / \""), c.exec(c.home, "/set sysinfo.parts temp cpu");
        clock += 60000, c.take(s);
        c.exec(b, "/sysinfo -say"), assert(all(c.take(s)) == "PRIVMSG #auto :P:temp / P:cpu\r\n");
        clock += 60000, c.take(s);
    }

    // the server's notices to its operators: *snotices (snotice.cpp), and what goes with it
    {
        auto pr = [](const char* t, LK k = LK::NOTICE) { return snote_parse(Line{0, k, "irc.t", t}); };
        auto full = [](const Snote& n) { std::string o; for (auto& [r, t] : n.parts) o += t; return o; };
        Snote n = pr("*** Notice -- Client connecting: bob (b@host.example) [192.0.2.7] {users}");
        assert(n.label == "CONNECT" && n.nick == "bob" && n.host == "host.example" && !n.alert && full(n) == "bob  b@host.example  192.0.2.7");
        n = pr("*** Notice -- Client exiting at leaf.t: eve (e@h) [Excess Flood] [192.0.2.9]");
        assert(n.label == "EXIT" && full(n) == "eve  Excess Flood  e@h  192.0.2.9  at leaf.t");
        n = pr("*** Notice -- [leaf.t] Something new: here"), assert(n.label == "NOTICE" && full(n) == "[leaf.t] Something new: here");
        assert(pr("*** Notice -- Link with leaf.t lost").alert && !pr("*** Notice -- Link with leaf.t established").alert && pr("\x02!op!\x02 hi all", LK::INFO).label == "WALLOPS");
        for (const char* t : {"", "*** ", "Client connecting: ", "Client exiting: x", "Client exiting: x (y) [", "Received KILL message for ", "Failed OPER attempt by ", "Spam: ", "[", "x "}) pr(t);  // cut short: no crash

        std::vector<std::string> got;
        auto was = c.cast;
        c.cast = [&](const std::string& j) { got.push_back(j); };
        std::string um = s->umodes;
        size_t lines = s->status->lines.size();
        s->umodes = "i", c.select(b);
        feed(":irc.t NOTICE me_ :*** Notice -- Client connecting: x (u@h) [::1]\r\n");
        assert(s->status->lines.size() == lines + 1 && !c.find(s, "*snotices"));  // not an oper: the server's tab
        s->umodes = "os";
        feed(":irc.t NOTICE me_ :connect.LOCAL_CLIENT_CONNECT Client connecting: x (u@h)\r\n:irc.t NOTICE me_ :*** Notice -- Client connecting: zed (z@host.example) [192.0.2.7] {users}\r\n");
        Buffer* sn = c.find(s, "*snotices");
        auto at = [&](Buffer* x) { size_t i = 0; while (c.bufs[i].get() != x) i++; return i; };
        assert(sn && sn->lines.size() == 2 && s->status->lines.size() == lines + 1 && at(sn) == at(s->status) + 1);  // the network's first
        feed(":irc.t NOTICE #auto :*** Notice -- said to the channel\r\n");
        assert(sn->lines.size() == 2 && c.find(s, "#auto")->lines.back().badge_kind != 's');  // the channel's, as any notice there
        assert(sn->unread == 2 && sn->activity == 1 && !got.empty());
        std::string web;
        for (auto& j : got) web += j;
        assert(has(web, "\"sn\":{\"l\":\"CONNECT\",\"c\":\"c\",\"p\":[[\"n\",\"zed\"],[\"t\",\"  \"],[\"d\",\"z@host.example\"],[\"t\",\"  \"],[\"d\",\"192.0.2.7\"]]},\"bk\":\"s\""));
        c.exec(c.home, "/set autosort.enabled on"), c.plug_tick(), assert(at(sn) == at(s->status) + 1), c.exec(c.home, "/set autosort.enabled off");
        feed(":nobody NOTICE me_ :*** Notice -- not from a server\r\n:bob!u@h NOTICE me_ :hi\r\n"), assert(sn->lines.size() == 2);
        feed(":op!u@h WALLOPS :hello opers\r\n"), assert(sn->lines.size() == 3 && sn->unread == 3);
        // one to act on: the tab in the highlight color, no bell, no copy in the first tab; our nick in one is no mention
        size_t home = c.home->lines.size();
        auto rung = c.bells;
        feed(":irc.t NOTICE me_ :*** Notice -- me_ used SANICK on a -> b\r\n"), assert(sn->activity == 1 && !sn->lines.back().hilight);
        feed(":irc.t NOTICE me_ :*** Notice -- Failed OPER attempt by eve (eve@bad.example)\r\n");
        assert(sn->activity == 3 && sn->lines.back().hilight && c.home->lines.size() == home && c.bells == rung);
        c.exec(c.home, "/set activity messages"), sn->activity = 0, feed(":irc.t NOTICE me_ :*** Notice -- Client exiting: x (u@h) [Quit] [::1]\r\n"), assert(sn->activity == 1), c.exec(c.home, "/set activity all");
        // the answer to a typed command, labeled: its tab
        s->caps.insert("labeled-response"), clock += 60000, c.take(s);
        c.exec(b, "/quote CLASS");
        std::string o = all(c.take(s)), lab = o.substr(7, o.find(' ') - 7);
        assert(o.rfind("@label=", 0) == 0), s->typed_at = 0, rung = c.bells;
        feed("@label=" + lab + " :irc.t NOTICE me_ :*** Notice -- me_ has no classes\r\n");
        assert(has(b->lines.back().text, "has no classes") && !b->lines.back().hilight && c.bells == rung);
        s->caps.erase("labeled-response"), s->label_next = 1, s->labels.clear();
        // the menus: Kill and G-line, with the host the notice says; the tab's turns the looks off
        auto item = [](const std::vector<std::pair<std::string, std::string>>& m, const std::string& cmd) { for (auto& i : m) if (i.second.rfind(cmd, 0) == 0) return true; return false; };
        assert(item(c.nick_menu(sn, "zed"), "/kill zed ") && item(c.nick_menu(sn, "zed"), "/gline *@host.example 1d ") && !item(c.nick_menu(sn, "nobody"), "/gline"));
        assert(item(c.tab_menu(sn), "/set snotice_format off"));
        // the terminal: the kind in the nick column, the tab in a color of its own; a right click on the nick opens that menu
        std::string theme = c.opt("general", "theme");
        c.exec(c.home, "/theme nord"), c.select(sn);
        Tui t(c);
        t.resize(100, 30);
        std::string fr = t.render(), pl = plain(fr);
        assert(has(pl, "CONNECT") && has(pl, "zed  z@host.example  192.0.2.7") && !has(pl, "*** Notice"));
        int row = 0, col = 0;  // where "zed" is drawn: rows are written from a cursor move on, a cell at a time
        for (size_t i = 0, y = 0, x = 0; i < fr.size() && !row;) {
            if (fr[i] == '\x1b') {
                size_t e = i + 2;
                while (e < fr.size() && !isalpha((unsigned char)fr[e])) e++;
                if (fr[e] == 'H') sscanf(fr.c_str() + i, "\x1b[%zu;%zuH", &y, &x);
                i = e + 1;
            } else if (fr.compare(i, 3, "zed") == 0) row = (int)y, col = (int)x;
            else x += cp_width(utf8_next(fr, i));
        }
        assert(row && col);
        std::string click = "\x1b[<2;" + std::to_string(col + 1) + ";" + std::to_string(row) + "M";
        t.input(click.data(), click.size()), t.resize(100, 30), pl = plain(t.render());
        assert(has(pl, " zed ") && has(pl, "G-line 1 day...") && has(pl, "Whois"));
        t.input("\x1b", 1), t.input("\x1b", 1), t.render();
        c.exec(c.home, "/set snotice_format off"), assert(item(c.tab_menu(sn), "/set snotice_format on") && has(c.web_theme(), "\"snf\":0")), t.resize(100, 30), assert(has(plain(t.render()), "zed  z@host.example"));
        c.exec(c.home, "/set snotice_format on"), assert(has(c.web_theme(), "\"snf\":1,\"swipe\":1") && has(c.web_theme(), "\"tab_snotices\":{"));
        c.exec(c.home, "/set mobile_gestures off"), assert(has(c.web_theme(), "\"swipe\":0")), c.exec(c.home, "/set mobile_gestures on");
        for (auto& n : theme_names()) {  // in every theme a color no other tab has, or italics; and it reads
            Theme th;
            assert(load_theme(n, th));
            Style tb = th.get("tabbar");
            RGB bg = tb.bg >= 0 ? tb.bg : th.get("default").bg;
            assert((th.star.attr & A_ITALIC) || (th.star.fg >= 0 && th.star.fg != tb.fg && readable(th.star.fg, bg) == th.star.fg));
        }
        c.exec(c.home, "/theme " + theme), s->umodes = um, c.select(b), c.exec(sn, "/close");

        // answers never go in *channels, a table
        c.exec(b, "/list"), clock += 60000, c.take(s);
        Buffer* ch = c.find(s, "*channels");
        feed(":x 321 me_ Channel :Users Name\r\n:x 322 me_ #a 3 :t\r\n:x 323 me_ :End\r\n"), c.select(ch);
        size_t rows = ch->lines.size();
        c.exec(ch, "/join #full"), feed(":x 471 me_ #full :Cannot join channel (+l)\r\n:x 221 me_ +i\r\n:x FAIL JOIN NOPE :no\r\n");
        assert(ch->lines.size() == rows && has(s->status->lines.back().text, "no (NOPE"));
        assert(!ch->unread), c.exec(ch, "/close"), c.select(b), clock += 60000, c.take(s);

        // a network's tab: the name you gave it, not the one it says; added without one, its own
        std::string host = c.cfg["server.ex"]["host"], net = s->network;
        s->network = "ExampleNet", assert(c.net_label(s) == "ex");
        c.cfg["server.ex"]["host"] = "ex", assert(c.net_label(s) == "ExampleNet");
        c.cfg["server.ex"]["host"] = host, s->network = net;

        // down and trying again: its menu and /disconnect stop that
        auto stop = [&] { for (auto& i : c.tab_menu(s->status)) if (i.first == "Stop reconnecting") return i.second; return std::string(); };
        assert(stop().empty() && item(c.tab_menu(s->status), "/disconnect"));
        auto state = s->state;
        s->state = SS::DISCONNECTED, s->want = true, assert(stop() == "/disconnect");
        c.exec(s->status, "/disconnect"), assert(!s->want && stop().empty() && has(s->status->lines.back().text, "Stopped reconnecting to ex"));
        s->state = state, s->want = true;
        for (auto& x : c.bufs) if (x->srv == s && x->joined) x->want = true;

        // Ctrl+Left / Ctrl+Right by word; Tab gives channels in a message, this tab's first, not in a command that takes others
        Tui k(c);
        k.resize(100, 30);
        auto in = [&](const std::string& x) { k.input(x.data(), x.size()); };
        in("one, caf\xc3\xa9 x\x1b[1;5D\x1b[1;5D|\x1b[1;5C|"), assert(has(plain(k.render()), "one, |caf\xc3\xa9| x"));
        in("\x15see #a\t"), k.resize(100, 30), assert(has(plain(k.render()), "see #auto "));
        in("\x15/me in #a\t"), k.resize(100, 30), assert(has(plain(k.render()), "/me in #auto "));
        in("\x15/whois #a\t"), k.resize(100, 30), assert(!has(plain(k.render()), "/whois #auto "));
        c.cast = was, clock += 60000, c.take(s);
    }

    // IRCv3 (ircv3.cpp)
    {
        auto by_name = [&](const std::string& n) -> Server* { for (auto& x : c.servers) if (x->name == n) return x.get(); return nullptr; };
        auto last = [](Buffer* x) { return x->lines.back().text; };
        auto in = [&](Server* x, const std::string& t) { c.feed(x, t.data(), t.size()); };
        clock += 60000, c.take(s);
        for (auto k : {"draft/chathistory", "batch", "message-tags", "draft/read-marker", "draft/message-redaction"}) s->caps.insert(k);
        feed(":me_!u@h JOIN #hist\r\n");
        Buffer* hb = c.find(s, "#hist");
        assert(has(all(c.take(s)), "CHATHISTORY LATEST #hist * 50\r\n"));
        feed(":x BATCH +h1 chathistory #hist\r\n@batch=h1;time=2026-12-01T10:00:00.000Z;msgid=a1 :bob!u@h PRIVMSG #hist :old one\r\n");
        assert(last(hb) == "You have joined #hist");  // not until the batch ends
        feed(":x BATCH -h1\r\n");
        assert(hb->lines.size() == 2 && hb->lines[0].text == "old one" && hb->lines[0].msgid == "a1" && last(hb) == "You have joined #hist");
        feed(":x BATCH +h2 chathistory #hist\r\n@batch=h2;time=2026-12-01T10:00:00.000Z;msgid=a1 :bob!u@h PRIVMSG #hist :old one\r\n:x BATCH -h2\r\n");
        assert(hb->lines.size() == 2);  // the same one again: left out
        feed("@msgid=m5 :bob!u@h PRIVMSG #hist :question\r\n");
        c.exec(hb, "/reply answer"), clock += 60000;
        assert(all(c.take(s)) == "@+draft/reply=m5 PRIVMSG #hist :answer\r\n" && has(last(hb), "bob: “question”") && has(last(hb), "answer"));
        feed("@+draft/reply=m5;msgid=m6 :carol!u@h PRIVMSG #hist :me too\r\n"), assert(has(last(hb), "↪ bob") && has(last(hb), "me too"));
        c.exec(hb, "/react \U0001F44D bob"), assert(all(c.take(s)) == "@+draft/react=\U0001F44D;+draft/reply=m5 TAGMSG #hist\r\n");
        feed("@+draft/react=\U0001F389;+draft/reply=m5 :carol!u@h TAGMSG #hist\r\n"), assert(has(last(hb), "carol reacted \U0001F389 to bob's message"));
        hb->nicks["carol"] = {"carol", ""};
        feed("@+typing=active :carol!u@h TAGMSG #hist\r\n"), assert(hb->typing.count("carol") && has(c.web_buf(hb, false), "\"typing\":[\"carol\"]"));
        feed(":carol!u@h PRIVMSG #hist :done typing\r\n"), assert(hb->typing.empty());
        feed("@+typing=active :carol!u@h TAGMSG #hist\r\n"), clock += 7000, c.chan_timers(), assert(hb->typing.empty());  // runs out
        feed(":bob!u@h REDACT #hist m5 :oops\r\n"), assert(has(c.by_msgid(hb, "m5")->text, "[message deleted: oops]"));
        c.exec(hb, "/redact"), assert(hb->lines.back().kind == LK::ERROR);  // ours had no msgid (no echo-message)
        assert(has(all(c.take(s)), "MARKREAD #hist timestamp=")), c.typed(hb, "hel"), c.typed(hb, "hell"), clock += 60000;
        { auto o = all(c.take(s)); if (o != "@+typing=active TAGMSG #hist\r\n") printf("GOT [%s]\n", o.c_str()); assert(o == "@+typing=active TAGMSG #hist\r\n"); }  // once, not per key
        s->tagdeny = "*", c.typed(hb, ""), c.typed(hb, "x"), clock += 60000, assert(c.take(s).empty()), s->tagdeny.clear();
        c.select(c.home), feed(":bob!u@h PRIVMSG #hist :unread\r\n"), assert(hb->activity);
        feed(":x MARKREAD #hist timestamp=" + iso_time(time(nullptr) + 5) + "\r\n"), assert(!hb->activity && !hb->unread);  // read on another client
        c.select(hb), clock += 60000, assert(c.take(s).empty());  // the server's marker is newer: nothing to send
        {   // +draft/channel-context: shown in its channel; /reply and /react answer privately, never to it
            feed("@msgid=w1;+draft/channel-context=#hist :carol!u@h PRIVMSG " + s->nick + " :psst\r\n");
            assert(has(last(hb), "[only you]") && hb->lines.back().more().whisper == "carol" && hb->lines.back().hilight && !c.find(s, "carol"));
            c.take(s), c.exec(hb, "/reply carol ok"), clock += 60000;
            auto o = all(c.take(s));
            assert(has(o, "@+draft/reply=w1;+draft/channel-context=#hist PRIVMSG carol :ok") && !has(o, "PRIVMSG #hist"));
            assert(has(last(hb), "[only carol]") && has(last(hb), "carol: \u201cpsst\u201d"));
            c.exec(hb, "/react X carol"), clock += 60000;
            assert(has(all(c.take(s)), "+draft/reply=w1;+draft/channel-context=#hist TAGMSG carol"));
            feed("@+draft/react=Y;+draft/reply=w1 :carol!u@h TAGMSG " + s->nick + "\r\n"), assert(has(last(hb), "[only you]") && has(last(hb), "carol reacted Y"));
            feed(":carol!u@h REDACT " + s->nick + " w1\r\n"), assert(has(c.by_msgid(hb, "w1")->text, "[message deleted"));
            feed("@+draft/channel-context=#hist :nobody!n@h PRIVMSG " + s->nick + " :not in there\r\n"), assert(!has(last(hb), "not in there"));
            assert(c.find(s, "nobody")), c.exec(c.find(s, "nobody"), "/close"), c.take(s);
        }
        {   // a theme's own status line and prompt; timestamp = off
            std::string bar;
            for (auto& r : bar_format("[$time]{ on $chan}\\{", {{"time", "1"}, {"chan", ""}})) bar += r.first;
            assert(bar == "[1]{" && fmt_time(0, "off").empty());
            auto was = c.theme.formats;
            c.theme.formats = {{"status", "XY-bar"}, {"prompt", "zz$tab>"}};
            Tui u(c);
            u.resize(100, 30), c.select(hb);
            std::string fr = u.render();
            assert(has(fr, "XY-bar") && has(fr, "zz#hist> "));
            c.exec(c.home, "/set input_prompt off"), u.resize(100, 30);
            assert(!has(u.render(), "zz#hist> ") && has(c.web_theme(), "\"ip\":0"));
            c.exec(c.home, "/set input_prompt on"), assert(has(c.web_theme(), "\"ip\":1"));
            c.theme.formats = was;
            // hilight_bar, join_text, part_text, self_text, [layout] nicklist_groups
            Theme wt = c.theme;
            auto wn = hb->nicks;
            u.resize(100, 30), fr = u.render(), assert(!has(fr, "\u258e") && !has(fr, "Operators"));
            c.theme.el["hilight_bar"] = {0x010203, -1, 0}, c.theme.el["join_text"] = {0x010204, -1, 0}, c.theme.el["part_text"] = {0x010205, -1, 0}, c.theme.el["self_text"] = {0x010206, -1, 0};
            c.theme.layout["nicklist_groups"] = "on", hb->nicks = {{"op1", {"op1", "@"}}, {"v1", {"v1", "+"}}, {"u1", {"u1", ""}}, {"u2", {"u2", ""}}};
            c.next_hilight = true, c.print(hb, LK::MSG, "lit", "u1"), c.print(hb, LK::JOIN, "came", "u2"), c.print(hb, LK::QUIT, "went", "u3"), c.print(hb, LK::MSG, "mine", s->nick, true);
            u.resize(100, 30), fr = u.render();
            assert(has(fr, "\u258e") && has(fr, "38;2;1;2;3") && has(fr, "38;2;1;2;4") && has(fr, "38;2;1;2;5") && has(fr, "38;2;1;2;6"));
            assert(has(fr, "4 users") && has(fr, "Operators") && has(fr, "Voiced") && has(fr, "Users") && has(fr, " u2"));
            for (int y = 8; y <= 14; y++) u.resize(100, y), u.render();  // a list cut anywhere, over a heading too
            c.theme = wt, hb->nicks = wn;
            for (int i = 0; i < 60; i++) c.print(hb, LK::MSG, "up " + std::to_string(i), "u1");
            u.resize(100, 30), u.render(), u.input("\x1b[5~", 4), u.render(), c.exec(hb, "/clear"), c.print(hb, LK::MSG, "alone", "u1");  // scrolled back, cleared, one line: read past the end
            assert(has(u.render(), "alone"));
        }

        // SASL SCRAM-SHA-256, RFC 7677's example
        c.exec(c.home, "/server scram.example 6697 -tls -name sc -nick user"), c.exec(c.home, "/set server.sc.sasl_user user"), c.exec(c.home, "/set server.sc.sasl_pass pencil");
        Server* sc = by_name("sc");
        c.connected(sc), c.take(sc);
        in(sc, ":x CAP * LS :sasl=PLAIN,SCRAM-SHA-256\r\n"), assert(all(c.take(sc)) == "CAP REQ :sasl\r\n");
        in(sc, ":x CAP * ACK :sasl\r\n"), assert(all(c.take(sc)) == "AUTHENTICATE SCRAM-SHA-256\r\n");
        in(sc, "AUTHENTICATE +\r\n"), assert(has(unb64(all(c.take(sc)).substr(13)), "n,,n=user,r="));
        sc->scram_nonce = "rOprNGfwEbeRWgbNEkqO", sc->scram_bare = "n=user,r=rOprNGfwEbeRWgbNEkqO";
        in(sc, "AUTHENTICATE " + b64("r=rOprNGfwEbeRWgbNEkqO%hvYDpWUa2RaTCAfuxFIlj)hNlF$k0,s=W22ZaJ0SNY7soEsUEjb6gQ==,i=4096") + "\r\n");
        assert(all(c.take(sc)) == "AUTHENTICATE " + b64("c=biws,r=rOprNGfwEbeRWgbNEkqO%hvYDpWUa2RaTCAfuxFIlj)hNlF$k0,p=dHzbZapWIk4jUhN+Ute9ytag9zjfMHgsqmmiz7AndVQ=") + "\r\n");
        in(sc, "AUTHENTICATE " + b64("v=6rriTRBi23WpRR/wtup+mMhUZUn/dB5nLTJRsjl95G4=") + "\r\n"), assert(all(c.take(sc)) == "AUTHENTICATE +\r\n");
        c.connected(sc), c.take(sc), in(sc, ":x CAP * LS :sasl=SCRAM-SHA-256\r\n:x CAP * ACK :sasl\r\nAUTHENTICATE +\r\n"), c.take(sc);
        sc->scram_nonce = "rOprNGfwEbeRWgbNEkqO", sc->scram_bare = "n=user,r=rOprNGfwEbeRWgbNEkqO";
        in(sc, "AUTHENTICATE " + b64("r=rOprNGfwEbeRWgbNEkqO%hvYDpWUa2RaTCAfuxFIlj)hNlF$k0,s=W22ZaJ0SNY7soEsUEjb6gQ==,i=4096") + "\r\n"), c.take(sc);
        in(sc, "AUTHENTICATE " + b64("v=AAAA") + "\r\n"), assert(all(c.take(sc)) == "AUTHENTICATE *\r\n");  // a server that doesn't know the password
        c.connected(sc), c.take(sc), in(sc, ":x CAP * LS :sasl=PLAIN\r\n:x CAP * ACK :sasl\r\n"), assert(all(c.take(sc)) == "CAP REQ :sasl\r\nAUTHENTICATE PLAIN\r\n");
        c.exec(c.home, "/set server.sc.sasl_mech external"), c.connected(sc), c.take(sc), in(sc, ":x CAP * LS :sasl=PLAIN\r\n");
        assert(all(c.take(sc)) == "CAP END\r\n");  // external without a certificate: no SASL

        // soju: one login, its networks appear
        c.exec(c.home, "/server soju.example 6697 -tls -name so"), c.exec(c.home, "/set server.so.sasl_pass pw");
        Server* so = by_name("so");
        c.connected(so), c.take(so);
        in(so, ":x CAP * LS :soju.im/bouncer-networks sasl\r\n:x CAP * ACK :soju.im/bouncer-networks sasl\r\nAUTHENTICATE +\r\n:x 903 me :ok\r\n:x 001 me :hi\r\n");
        assert(has(all(c.take(so)), "BOUNCER LISTNETWORKS\r\n"));
        in(so, ":x BOUNCER NETWORK 7 name=libera;host=irc.libera.chat;state=connected\r\n");
        Server* kid = by_name("so/libera");
        assert(kid && c.opt("server.so/libera", "bouncer_netid") == "7" && c.opt("server.so/libera", "sasl_pass") == "pw");
        c.connected(kid), c.take(kid), in(kid, ":x CAP * LS :sasl\r\n:x CAP * ACK :sasl\r\nAUTHENTICATE +\r\n:x 903 me :ok\r\n");
        assert(has(all(c.take(kid)), "BOUNCER BIND 7\r\nCAP END\r\n"));
        in(so, ":x BOUNCER NETWORK 7 *\r\n"), assert(!by_name("so/libera") && !c.cfg.count("server.so/libera"));
        for (auto n : {"sc", "so"}) c.exec(c.home, std::string("/server del ") + n);
        c.select(b), clock += 60000, c.take(s);
    }

    // dropzone
    std::vector<Upload> ups;
    c.upload = [&](Upload&& u) { ups.push_back(std::move(u)); };
    assert(!c.drop_check(b->id, 10).empty());  // off
    c.exec(c.home, "/plugin enable dropzone");
    assert(has(c.web_buf(b, false), "\"drop\":1") && !has(c.web_buf(c.home, false), "\"drop\""));
    assert(c.drop_check(b->id, 0) != "" && c.drop_check(b->id, 6 << 20) != "" && c.drop_check(c.home->id, 10) != "" && c.drop_check(b->id, 10) == "");
    c.drop_take(b->id, "a\"b\r\n.png", std::string(2048, 'x'));
    assert(ups.size() == 1 && ups[0].name == "ab.png" && ups[0].services == "litterbox uguu" && c.drop_check(b->id, 10) != "");  // one at a time
    Upload up = ups[0];
    up.url = "https://litter.catbox.moe/x.png", up.host = "litterbox";
    clock += 60000, c.take(s), c.uploaded(up);
    assert(has(b->lines.back().text, "https://litter.catbox.moe/x.png") && c.take(s).empty());  // only shown
    c.exec(c.home, "/plugin set dropzone action send"), c.drop_take(b->id, "b.png", "x"), up.name = "b.png", c.uploaded(up);
    assert(all(c.take(s)) == "PRIVMSG #auto :https://litter.catbox.moe/x.png\r\n");
    up.url.clear(), up.err = "refused", c.drop_take(b->id, "c", "x"), c.uploaded(up), assert(b->lines.back().kind == LK::ERROR);
    c.exec(c.home, "/plugin set dropzone service imgur"), assert(c.home->lines.back().kind == LK::ERROR);
    c.exec(c.home, "/plugin disable dropzone");

    // e2e: scrypt as RFC 7914 and Python's hashlib say, then two clients talking
    {
        std::string k;
        assert(scrypt("", "", 16, 1, 1, k, 64) && b64(k).rfind(b64(std::string("\x77\xd6\x57\x62\x38\x65\x7b\x20\x3b\x19\xca\x42", 12)), 0) == 0);
        assert(scrypt("password", "NaCl", 1024, 8, 16, k, 64) && (unsigned char)k[0] == 0xfd && (unsigned char)k[1] == 0xba && (unsigned char)k[63] == 0x40);
        std::string want = "\xb5\xcf\x3d\x66\x9a\x04\x5a\xc5\xca\xc4\xed\x20\xbe\x9d\xb8\x8a\xc6\xc2\xfd\xa0\x92\xbc\x5e\xad\xcf\x36\x88\x3a\x64\x58\x61\x22";
        assert(e2e_key("pencil sharpener", "isekur-chan:#x") == want);  // N 2^15: the key a full iSekur makes
        std::string sealed = e2e_seal(want, "hi", "a"), out;
        assert(e2e_open(want, sealed, out, "a") && out == "hi" && !e2e_open(want, sealed, out, "b") && !e2e_open(want, sealed.substr(4), out, "a"));
    }
    {
        Core d;
        d.now_ms = [&] { return clock; };
        d.init(ini_parse("[general]\nnick = bob\n", false));
        d.exec(d.home, "/server irc.example.org -name ex -nick bob");
        Server* ds = d.servers.at(0).get();
        d.connected(ds), d.feed(ds, ":x 001 bob :hi\r\n", 16);
        auto pump = [&] {  // what each sends reaches the other, as the server would pass it on
            for (int i = 0; i < 6; i++) {
                clock += 60000;
                for (auto& l : c.take(s)) if (l.rfind("PRIVMSG bob ", 0) == 0) { std::string x = ":me_!u@h " + l; d.feed(ds, x.data(), x.size()); }
                for (auto& l : d.take(ds)) if (l.rfind("PRIVMSG me_ ", 0) == 0) feed(":bob!u@h " + l);
            }
        };
        c.exec(b, "/e2e bob"), assert(c.ask_buf && c.ask_buf->name == "bob");  // no password typed: it is asked for, hidden
        c.exec(c.ask_buf, "correct horse"), pump();
        assert(has(ds->status->lines.back().text, "wants an encrypted conversation"));  // no tab yet: the network's
        d.exec(ds->status, "/e2e me_ correct horse"), pump();
        Buffer* dq = d.find(ds, "me_");
        Buffer* cq = c.find(s, "bob");
        assert(c.e2e_on(cq) && d.e2e_on(dq) && has(c.web_buf(cq, false), "\"e2e\":1"));
        c.exec(cq, "secret plans"), clock += 60000;
        std::string wire = all(c.take(s));
        assert(has(wire, "PRIVMSG bob :+iSE2 ") && !has(wire, "secret"));
        d.feed(ds, (":me_!u@h " + wire).data(), wire.size() + 9);
        assert(dq->lines.back().text == "secret plans" && dq->lines.back().e2e && cq->lines.back().e2e);
        feed(":bob!u@h PRIVMSG me_ :" + wire.substr(wire.find("+iSE2")));  // our own line sent back as bob's: refused
        assert(cq->lines.back().text != "secret plans" && !cq->lines.back().e2e);
        d.exec(dq, "/e2e off"), pump();
        assert(!c.e2e_on(cq) && !d.e2e_on(dq));
        // wrong password: both told
        c.exec(cq, "/e2e bob one"), pump(), d.exec(dq, "/e2e me_ two"), pump();
        assert(!c.e2e_on(cq) && has(cq->lines.back().text, "mismatch"));
        // a channel: the same password opens it, and its key is kept while #auto is in autojoin
        c.exec(b, "/e2e #auto pencil sharpener"), assert(c.e2e_on(b) && has(c.opt("server.ex", "e2e_keys"), "#auto:" + b64(e2e_key("pencil sharpener", "isekur-chan:#auto"))));
        clock += 60000, c.take(s), c.exec(b, "/me whispers"), clock += 60000;
        wire = all(c.take(s));
        d.exec(ds->status, "/e2e #auto x");  // not joined there
        assert(ds->status->lines.back().kind == LK::ERROR);
        std::string body = wire.substr(wire.find("+iSE2"));
        body.pop_back(), body.pop_back();
        std::string open;
        assert(e2e_open(e2e_key("pencil sharpener", "isekur-chan:#auto"), body.substr(6), open, "#auto me_") && open == "\1ACTION whispers\1");
        c.exec(b, "/e2e off"), assert(!c.e2e_on(b) && c.opt("server.ex", "e2e_keys").empty());
        for (const char* x : {":bob!u@h PRIVMSG me_ :\1ISEKUR-E2E zz\1\r\n", ":bob!u@h PRIVMSG me_ :\1ISEKUR-E2E-OK zz\1\r\n", ":bob!u@h PRIVMSG me_ :+iSE2 \r\n", ":bob!u@h PRIVMSG #auto :+iSE2 AAAA\r\n"}) feed(x);
        clock += 60000, c.take(s);
    }

    // logs: only with a card
    c.exec(c.home, "/log on"), assert(c.home->lines.back().kind == LK::ERROR && !c.on("general", "log"));
    for (const char* x : {"/set sd.pins 1,2", "/set sd.pins 1,2,2", "/set sd.pins 1,2,99", "/set sd.pins a,b,c"}) c.exec(c.home, x), assert(c.home->lines.back().kind == LK::ERROR);
    c.exec(c.home, "/set sd.pins 39,38,40"), assert(c.opt("sd", "pins") == "39,38,40");
    char card[] = "/tmp/isekur-sd-XXXXXX";
    assert(mkdtemp(card));
    std::string cdir = std::string(card) + "/logs";
    c.card_in(cdir), c.exec(c.home, "/log on"), assert(c.on("general", "log"));
    assert(has(c.web_theme(), "\"logs\":1"));
    feed(":r!u@h PRIVMSG #auto :logged \x02line\x02\r\n"), feed(":r!u@h PRIVMSG me_ :a query\r\n"), feed(":z!u@h JOIN #auto\r\n:z!u@h CHGHOST u new.example\r\n:op!u@h KICK #auto z :flood\r\n");
    clock += 1000, c.tick();
    auto lf = c.log_files();
    assert(lf.size() == 2 && lf[0].net == "ex" && lf[0].name == "#auto" && lf[1].name == "r");
    {
        std::ifstream in(lf[0].path);
        std::string body((std::istreambuf_iterator<char>(in)), {});
        assert(has(body, "<r> logged line\n") && has(body, "-!- z ") && !has(body, "\x02"));
    }
    {  // /logs in the console: the tree, the day's text, a search
        Tui lg(c);
        c.select(c.find(s, "#auto")), lg.resize(110, 40), lg.input("/logs\r", 6);
        std::string o = lg.render();
        assert(has(o, " Logs ") && has(o, "ex") && has(o, "#auto") && has(o, lf[0].day) && has(o, "logged line"));  // this tab's day is open
        lg.input("/", 1), lg.input("LOGGED nick:r\r", 14), lg.resize(110, 40), o = lg.render();
        assert(has(o, "1 hit") && has(o, "<r> logged line"));
        lg.input("\x1b", 1), lg.resize(110, 40), o = lg.render();  // Esc: the search first
        assert(has(o, " Logs ") && !has(o, "1 hit"));
        lg.input("c", 1), lg.resize(110, 40), o = lg.render();  // the calendar of #auto, then its day opened from it
        assert(has(o, "Calendar") && has(o, "1 day with a log"));
        lg.input("\x1b[A", 3), lg.input("\x1b[B", 3), lg.input("\r", 1), lg.resize(110, 40), o = lg.render();
        assert(!has(o, "Calendar") && has(o, "logged line"));
        lg.input("d", 1), lg.resize(110, 40), o = lg.render();  // delete asks first; n leaves it
        assert(has(o, "Delete 1 log file of #auto") && has(o, "y: yes"));
        lg.input("n", 1), lg.resize(110, 40), assert(!has(lg.render(), "y: yes") && c.log_files().size() == 2);
        // narrow: every key is in sight, on two rows, and a whole date fits; events hidden: a kick stays
        lg.resize(60, 24), o = plain(lg.render()), assert(has(o, "d: delete (D: all)") && has(o, "q: close") && has(o, lf[0].day) && has(o, "changed host to"));
        lg.input("e", 1), lg.resize(60, 24), o = plain(lg.render());
        assert(has(o, "events hidden") && !has(o, "changed host to") && !has(o, "has joined") && has(o, "was kicked"));
        lg.input("/nowhere\r", 9), lg.resize(110, 40), assert(has(plain(lg.render()), "Every day of #auto was searched")), lg.input("\x1b", 1);
        lg.input("q", 1), lg.resize(110, 40), assert(!has(lg.render(), " Logs "));
    }
    std::string lj = all(c.web_input("{\"t\":\"logread\",\"buf\":1,\"net\":\"ex\",\"name\":\"#auto\",\"day\":\"" + lf[0].day + "\"}"));
    assert(has(lj, "\"x\":\"logged line\"") && has(lj, "\"k\":\"join\""));
    std::string fj = all(c.web_input("{\"t\":\"logfind\",\"buf\":1,\"net\":\"ex\",\"q\":\"LOGGED nick:r\"}"));
    assert(has(fj, "logged line") && !has(fj, "a query"));
    js << all(c.web_input("{\"t\":\"logs\",\"buf\":1}")) << "\n" << lj << "\n" << fj << "\n";
    for (const char* x : {"{\"t\":\"logread\",\"buf\":1,\"net\":\"../..\",\"name\":\"x\",\"day\":\"1\"}", "{\"t\":\"logfind\",\"buf\":1}"}) c.web_input(x);
    assert(has(all(c.web_input("{\"t\":\"logrm\",\"buf\":1,\"net\":\"ex\",\"name\":\"r\"}")), "\"n\":1") && c.log_files().size() == 1);
    assert(c.log_remove("ex", "", "") == 1 && c.log_files().empty());
    // the card taken out: what is waiting fails, logging stops, nothing else breaks
    rmdir(cdir.c_str());
    std::string gone = std::string(card) + "/nope/logs";
    // /help: every command has its details; /help <cmd> shows them and its examples; /guide's pages fit 80x24
    {
        for (auto& k : COMMANDS) if (!help_has(k.name)) fprintf(stderr, "no help for /%s\n", k.name), assert(false);
        c.exec(c.home, "/help kb");
        std::string kb = c.home->lines.back().text;  // one line of several rows: usage, summary, aliases, the details, the examples
        auto kr = split(kb, '\n');
        assert(c.home->lines.back().badge_kind == 'h' && mirc_strip(kr[0]) == "/kickban nick [reason]" && kr[1] == "Ban and kick" && mirc_strip(kr[2]) == "Also /kb" && kr[3].empty() && has(kb, "\n\x1f" "Examples\x1f\n") && has(kb, "/kb troll bye"));
        c.exec(c.home, "/help"), assert(has(c.home->lines.back().text, "\n  \x02/whois\x02\tWho someone is") && has(c.home->lines.back().text, "// sends a line that starts with /"));
        {  // taller than the screen: PgUp goes through all of it, a screen less a row at a time, and PgDn comes back
            c.select(c.home);
            Tui th(c);
            th.resize(100, 24);
            std::string o = th.render();
            assert(!has(o, "iSekur commands") && has(o, "// sends a line"));
            std::string all_ = o;
            int ups = 0;
            for (; ups < 40 && !has(all_, "iSekur commands"); ups++) th.input("\x1b[5~", 4), th.resize(100, 24), all_ += th.render();
            assert(ups > 3 && ups < 14);
            for (auto& k : COMMANDS) if (find_command(k.name)) assert(has(all_, "/" + std::string(k.name)));
            for (int i = 0; i < ups; i++) th.input("\x1b[6~", 4), th.resize(100, 24), o = th.render();
            assert(has(o, "// sends a line") && !has(o, "-- MORE --"));
            for (auto [w, h] : {std::pair<int, int>{20, 6}, {44, 24}, {60, 10}, {300, 120}}) for (const char* k : {"\x1b[5~", "\x1b[5~", "\x1b[6~"}) th.resize(w, h), th.render(), th.input(k, 4), th.render();
        }
        c.exec(c.home, "/help nosuch"), assert(c.home->lines.back().kind == LK::ERROR);
        for (size_t p = 0; p < guide_pages(); p++) {
            assert(guide_page(p).size() <= 24 - 6);  // title, lines, a blank, the footer, under the topic, status and input rows
            for (auto* l : guide_page(p)) {
                std::string s = l;
                int w = 0;
                for (size_t i = 0; i < s.size();) w += cp_width(utf8_next(s, i));
                if (w > 78) fprintf(stderr, "guide page %zu: %d columns: %s\n", p + 1, w, l), assert(false);
            }
        }
        Buffer* was = c.active;
        c.exec(c.home, "/guide 2"), assert(c.active->name == "*guide" && has(c.active->lines.front().text, "Connect to a network"));
        Tui g(c);
        g.resize(80, 24), g.render();
        g.input("\x1b[C", 3), assert(has(c.active->lines.front().text, "Channels"));
        g.input("\x1b[D", 3), g.input("\x1b[D", 3), assert(has(c.active->lines.front().text, "Welcome"));
        c.exec(c.active, "/guide off"), assert(!c.on("general", "show_guide"));
        c.close(c.active), c.select(was);
    }
    // spoilers, /sv, /statusbar
    {
        Buffer* ch = c.find(s, "#auto");
        clock += 60000, c.take(s);
        c.exec(ch, "/spoiler the butler did it"), assert(has(all(c.take(s)), "PRIVMSG #auto :\x03" "01,01the butler did it\x0f"));
        feed(":ann!u@h PRIVMSG #auto :ending: \x03" "1,1she lives\x03\r\n");
        c.exec(ch, "/reveal"), assert(ch->lines.back().text == "Spoiler from ann: ending: she lives");
        c.exec(ch, "/reveal me_"), assert(ch->lines.back().text == "Spoiler from you: the butler did it");
        c.exec(ch, "/reveal zed"), assert(has(ch->lines.back().text, "No spoiler from zed"));
        c.exec(ch, "/sv"), assert(has(ch->lines.back().text, "iSekur " ISEKUR_VERSION));
        clock += 60000, c.take(s), c.exec(ch, "/sv -yes"), assert(has(all(c.take(s)), "\1ACTION is using iSekur"));
        c.exec(ch, "/statusbar up mem"), assert(c.opt("general", "statusbar") == "up mem");
        c.exec(ch, "/statusbar lag on"), assert(c.opt("general", "statusbar") == "up mem lag");
        c.exec(ch, "/statusbar mem off"), assert(c.opt("general", "statusbar") == "up lag");
        c.exec(ch, "/statusbar bat"), assert(ch->lines.back().kind == LK::ERROR);
        c.bar_part = [](const std::string& p) { return p == "up" ? std::string("up 1h02m") : std::string(); };
        Tui sb(c);
        c.select(ch), sb.resize(120, 30);
        std::string o = sb.render();
        assert(has(o, "up 1h02m") && has(o, "Lag ") && has(o, "[auto") == false);
        c.exec(ch, "/statusbar off"), assert(c.opt("general", "statusbar").empty());
        c.bar_part = nullptr;
    }
    // /update: the image checked before anything is written
    {
        std::string img(4096, '\0'), v;
        img[0] = (char)0xE9, img[12] = 9;
        const unsigned char magic[] = {0x32, 0x54, 0xCD, 0xAB};
        memcpy(&img[32], magic, 4), memcpy(&img[48], "0.2.0-esp32", 11), memcpy(&img[80], "isekur-esp32", 12);
        auto hex = [](const std::string& d) { std::string o; char t[3]; for (unsigned char ch : sha256(d)) snprintf(t, 3, "%02x", ch), o += t; return o; };
        assert(ota_check(img, hex(img), v) == "" && v == "0.2.0-esp32");
        assert(ota_check(img, " " + hex(img) + "\n", v) == "");                                            // as a .sha256 file has it
        assert(has(ota_check(img, std::string(64, 'a'), v), "sha256") && has(ota_check(img, "", v), "no sha256"));
        std::string other = img; other[12] = 0;
        assert(has(ota_check(other, hex(other), v), "another chip"));
        other = img, memcpy(&other[80], "esp-at\0\0\0\0\0\0", 12), assert(has(ota_check(other, hex(other), v), "not isekur-esp32's"));
        std::vector<std::string> flashed;
        int gets = 0;
        c.ota_flash = [&](std::string i) { flashed.push_back(i); };
        c.ota_get = [&](const std::string&) { gets++; };
        c.ota_info = [] { return std::string("slot ota_0"); };
        assert(c.opt("update", "url") == "https://github.com/gcanosa/isekur-esp32/releases/latest/download/isekur-esp32-n16r8.bin");  // this project's latest, unless set
        c.exec(c.home, "/update now"), assert(c.ask_buf == c.home && !gets && !c.ota_busy);                // it asks first, with the risk
        c.exec(c.home, "no"), assert(!gets && !c.ota_busy && has(c.home->lines.back().text, "Not updated"));
        c.exec(c.home, "/update now"), c.exec(c.home, ""), assert(!gets && has(c.home->lines.back().text, "Cancelled"));
        c.exec(c.home, "/update https://example.org/x.bin"), assert(!gets), c.exec(c.home, "YES"), assert(gets == 1 && c.ota_busy);
        c.exec(c.home, "/update now"), assert(has(c.home->lines.back().text, "under way") && gets == 1);
        c.update_got(img, hex(img), "x"), assert(flashed.size() == 1 && !c.ota_busy);
        memcpy(&img[48], ISEKUR_VERSION "\0", sizeof ISEKUR_VERSION);
        c.update_got(img, hex(img), "x"), assert(flashed.size() == 1 && has(c.home->lines.back().text, "Already running"));
        c.update_got(img, hex(img), "x", true), assert(flashed.size() == 2);
        c.update_got("", "can't get it", "x"), assert(has(c.home->lines.back().text, "can't get it") && flashed.size() == 2);
        c.ota_flash = nullptr, c.ota_get = nullptr, c.ota_info = nullptr;
    }
    // /backup, /restore: to the card and back; iSekur's own file, its sealed passwords opened; the board's login kept
    {
        int reboots = 0;
        Ini was = c.cfg;
        c.reboot = [&] { reboots++; };
        c.cfg["login"]["user"] = "tester", c.cfg["login"]["hash"] = "pbkdf2$sha256$1$aa$bb", c.cfg["wifi"]["ssid"] = "home";
        c.exec(c.home, "/backup short"), assert(c.home->lines.back().kind == LK::ERROR && c.backup_file.empty());
        c.cfg["general"]["nick"] = "before";
        c.exec(c.home, "/backup correct horse");
        assert(c.backup_file.rfind("iSEBAK1", 0) == 0 && has(c.home->lines.back().text, "SD card, backups/isekur-"));
        c.cfg["general"]["nick"] = "after";
        c.exec(c.home, "/restore wrong-pass"), assert(c.home->lines.back().kind == LK::ERROR && has(c.home->lines.back().text, "wrong passphrase") && !reboots);
        c.exec(c.home, "/restore correct horse"), assert(reboots == 1 && c.opt("general", "nick") == "before" && c.save);
        std::string sk(32, 'k'), salt = rnd_bytes(16), conf = "[server.desk]\nhost = irc.example\nsasl_pass = enc:" + e2e_seal(sk, "s3cret", "") +
            "\nperform = /msg a hi && enc:" + e2e_seal(sk, "/msg NickServ IDENTIFY pw", "") + "\n";
        c.restore_file = backup_seal({{"isekur.conf", conf}, {"secret.key", sk}, {"plugins/x.lua", "print(1)"}}, e2e_key("deskpass12", salt), salt);
        c.exec(c.home, "/restore deskpass12");
        assert(reboots == 2 && c.cfg["server.desk"]["sasl_pass"] == "s3cret" && c.cfg["server.desk"]["perform"] == "/msg a hi && /msg NickServ IDENTIFY pw");
        assert(c.cfg["login"]["hash"] == "pbkdf2$sha256$1$aa$bb" && c.cfg["wifi"]["ssid"] == "home" && c.restore_file.empty() && !c.cfg.count("server.lan"));
        std::vector<std::pair<std::string, std::string>> got;
        std::string err, bad = c.backup_file;
        bad[bad.size() - 1] ^= 1;
        assert(!backup_open(bad, e2e_key("correct horse", backup_salt(bad)), got, err) && has(err, "damaged"));
        c.reboot = nullptr, c.cfg = was;
    }
    c.card_in(gone), feed(":r!u@h PRIVMSG #auto :lost\r\n"), clock += 1000, c.tick();
    assert(c.log_dir.empty() && c.home->lines.back().kind == LK::ERROR && has(c.web_theme(), "\"logs\":0"));
    feed(":r!u@h PRIVMSG #auto :after\r\n"), clock += 1000, c.tick();
    remove(lf[0].path.c_str()), rmdir((cdir + "/ex").c_str()), rmdir(cdir.c_str()), rmdir(card);
    c.exec(c.home, "/set general.log off");
    for (auto& x : web) js << x << "\n";
    js << c.web_snapshot()[0] << "\n";
    js.close();

    // what the full iSekur has besides: oper commands, /oper's hidden prompt, /register, rejoin_on_kick, invite_join,
    // hilight_window, join_filter, CTCP switches, /fold, /typing, log_keep, check_updates
    {
        c.select(b), clock += 60000, c.take(s);
        assert(to_server("kill", "bob you are bad") == "KILL bob :you are bad" && to_server("kill", "bob") == "KILL bob");
        assert(to_server("gline", "*@h 1d spam bots") == "GLINE *@h 1d :spam bots" && to_server("kline", "3600 *@h abuse") == "KLINE 3600 *@h :abuse");
        assert(to_server("gline", "*@h spam") == "GLINE *@h :spam" && to_server("wallops", ":already") == "WALLOPS :already" && to_server("rehash", "") == "REHASH");
        c.exec(b, "/kill bob go away"), c.exec(b, "/sapart bob #auto"), c.exec(b, "/chghost bob"), assert(b->lines.back().kind == LK::ERROR);
        assert((clock += 60000, all(c.take(s))) == "KILL bob :go away\r\nSAPART bob #auto\r\n");
        c.exec(b, "/umode +x"), assert((clock += 60000, all(c.take(s))) == "MODE me_ +x\r\n");
        c.exec(b, "/oper admin"), assert(c.ask_buf == b && c.take(s).empty() && has(c.web_buf(b, false), "\"ask\":") == false);  // asked in the console
        size_t n = b->lines.size();
        c.exec(b, "s3cret"), assert((clock += 60000, all(c.take(s))) == "OPER admin :s3cret\r\n" && !c.ask_buf && b->lines.size() == n);  // never shown
        c.from_web = true, c.exec(b, "/oper admin"), c.from_web = false;
        assert(has(c.web_buf(b, false), "\"ask\":{\"title\":\"\",\"label\":\"oper password for admin\""));
        c.exec(b, "typed in the console"), assert(c.ask_buf == b);  // only the side that asked answers
        c.take(s), c.web_input("{\"t\":\"input\",\"buf\":" + std::to_string(b->id) + ",\"text\":\"\"}");
        assert(!c.ask_buf && b->lines.back().text == "Cancelled" && c.take(s).empty());
        c.exec(b, "/oper admin pw"), assert((clock += 60000, all(c.take(s))) == "OPER admin :pw\r\n");
        // /register: draft/account-registration; the password becomes sasl_pass once it worked
        c.exec(b, "/register"), assert(has(b->lines.back().text, "no account registration"));
        s->caps.insert("draft/account-registration"), s->cap_vals["draft/account-registration"] = "email-required";
        c.exec(b, "/register"), assert(has(b->lines.back().text, "needs an email"));
        c.exec(b, "/register me@example.org"), c.exec(b, "acc0untpw"), assert((clock += 60000, all(c.take(s))) == "REGISTER * me@example.org :acc0untpw\r\n");
        std::string su = c.cfg["server.ex"]["sasl_user"];
        c.cfg["server.ex"].erase("sasl_user"), feed(":x REGISTER SUCCESS me_ :Account created\r\n");
        assert(c.cfg["server.ex"]["sasl_user"] == "me_" && c.cfg["server.ex"]["sasl_pass"] == "acc0untpw" && s->reg_pass.empty());
        c.cfg["server.ex"]["sasl_user"] = su, c.cfg["server.ex"]["sasl_pass"] = "hunter2";
        c.exec(b, "/verify me_ 4f2a"), assert((clock += 60000, all(c.take(s))) == "VERIFY me_ 4f2a\r\n");
        feed(":x FAIL REGISTER WEAK_PASSWORD :Too short\r\n"), assert(b->lines.back().text == "REGISTER: Too short (WEAK_PASSWORD)");
        s->caps.erase("draft/account-registration");
        c.exec(b, "/auth"), assert((clock += 60000, all(c.take(s))) == "AUTHENTICATE PLAIN\r\n"), feed("AUTHENTICATE +\r\n:x 903 me_ :ok\r\n"), assert(!has((clock += 60000, all(c.take(s))), "CAP END"));
        // rejoin_on_kick, invite_join, part_message
        feed(":op!u@h KICK #auto me_ :out\r\n"), assert(!b->joined && c.take(s).empty());
        c.exec(b, "/set server.ex.rejoin_on_kick on"), feed(":me_!u@h JOIN #auto\r\n"), c.take(s), feed(":op!u@h KICK #auto me_ :out\r\n");
        assert(has((clock += 60000, all(c.take(s))), "JOIN #auto key\r\n") && b->lines.back().text == "Rejoining #auto (rejoin_on_kick)");
        feed(":me_!u@h JOIN #auto\r\n"), c.take(s);
        feed(":bob!u@h INVITE me_ :#inv\r\n"), assert(c.take(s).empty());
        c.exec(b, "/set general.invite_join on"), feed(":bob!u@h INVITE me_ :#inv\r\n"), assert((clock += 60000, all(c.take(s))) == "JOIN #inv\r\n");
        c.exec(b, "/ignore bob"), feed(":bob!u@h INVITE me_ :#inv2\r\n"), assert(c.take(s).empty()), c.exec(b, "/unignore bob");
        c.exec(b, "/set general.invite_join off");
        feed(":me_!u@h JOIN #pm\r\n"), c.take(s), c.exec(c.find(s, "#pm"), "/part"), assert(has((clock += 60000, all(c.take(s))), "PART #pm :iSekur IRC: v" ISEKUR_VERSION "\r\n"));
        // CTCP answers can be turned off
        feed(":zed!u@h PRIVMSG me_ :\1VERSION\1\r\n"), assert(has((clock += 60000, all(c.take(s))), "NOTICE zed :\1VERSION iSekur"));
        clock += 3000, feed(":me_!u@h PRIVMSG me_ :\1VERSION\1\r\n"), assert(has((clock += 60000, all(c.take(s))), "NOTICE me_ :\1VERSION iSekur"));  // to ourselves: answered, as iSekur
        { size_t n = s->status->lines.size(); feed(":me_!u@h NOTICE me_ :\1VERSION x\1\r\n"), feed(":me_!u@h NOTICE me_ :\1VERSION x\1\r\n"), assert(s->status->lines.size() <= n + 1); }  // its second copy: dropped
        c.exec(b, "/ctcp zed PING 1"), c.take(s), feed(":zed!u@h NOTICE me_ :\1PING " + std::to_string(clock - 250) + "\1\r\n"), assert(b->lines.back().text == "CTCP PING reply from zed: 0.250s");  // where it was typed
        c.exec(b, "/set ctcp_version off"), clock += 3000, feed(":zed!u@h PRIVMSG me_ :\1VERSION\1\r\n"), assert(c.take(s).empty()), c.exec(b, "/set ctcp_version on");
        // hilight_window: a copy in the first tab; off per network
        feed(":carol!u@h PRIVMSG #auto :me_: look\r\n");
        assert(c.home->lines.back().text == "\x02[ex/#auto]\x02 me_: look" && c.home->lines.back().hilight && c.home->activity == 3);
        c.exec(b, "/set server.ex.hilight_window off"), n = c.home->lines.size(), feed(":carol!u@h PRIVMSG #auto :me_: again\r\n"), assert(c.home->lines.size() == n);
        // join_filter: a new channel's /quiet
        c.exec(b, "/set general.join_filter smart"), feed(":me_!u@h JOIN #jf\r\n"), assert(c.find(s, "#jf")->quiet == 's' && has(c.web_buf(c.find(s, "#jf"), false), "\"q\":2"));
        c.exec(b, "/set general.join_filter bogus"), assert(b->lines.back().kind == LK::ERROR), c.exec(b, "/set general.join_filter off");
        {  // /set activity: which lines mark a tab
            Buffer* ac = c.find(s, "#auto");
            c.select(c.home);
            auto lit = [&](const std::string& l) { ac->activity = 0; feed(l + "\r\n"); return ac->activity; };
            assert(lit(":bo!u@h JOIN #auto") == 1);
            c.exec(b, "/set general.activity messages"), c.select(c.home);
            assert(lit(":cy!u@h JOIN #auto") == 0 && lit(":bo!u@h PRIVMSG #auto :hi") == 2 && lit(":bo!u@h NOTICE #auto :psst") == 2);
            c.exec(b, "/set server.ex.activity highlights"), c.select(c.home);
            assert(lit(":bo!u@h PRIVMSG #auto :hi") == 0 && lit(":bo!u@h PRIVMSG #auto :me_: hi") == 3);
            assert(lit(":bo!u@h KICK #auto me_ :out") == 1);
            c.exec(b, "/set server.ex.activity \"\""), c.exec(b, "/set general.activity all"), feed(":me_!u@h JOIN #auto\r\n"), c.select(b);
        }
        // /typing: the line types itself out (and channels go quiet while it's on)
        c.exec(b, "/typing on"), assert(c.on("general", "typing_effect") && c.find(s, "#jf")->quiet == 's' && b->quiet == 'a' && b->quiet_typing);
        feed(":carol!u@h PRIVMSG #auto :typing out a long line here\r\n");
        assert(b->lines.back().typed_at == clock && has(c.web_line(b->lines.back()), "\"ty\":1") && c.typing_until == clock + 2100);
        {
            Tui ty(c);
            c.select(b), ty.resize(100, 20), clock += 300;
            std::string o = ty.render();
            assert(has(o, "▌") && !has(o, "line here"));  // a part of it, and the cursor
            clock += 3000, o = ty.render(), assert(!has(o, "▌"));
        }
        {  // /about: the *about tab, its text typed out in turn while it is shown, a light crossing the logo; the webchat's dialog gets the whole page
            Tui ab(c);
            c.select(c.home), ab.resize(110, 40), c.exec(c.home, "/about");
            Buffer* a = c.find(nullptr, "*about");
            assert(a == c.active && a->lines.size() > 15 && a->lines[7].text.empty());  // the typed line starts empty
            clock += 1000, ab.render(), clock += 4000, ab.render();
            assert(a->lines[7].text.find("the lite iSekur, on") != std::string::npos || a->lines[7].text.size() > 3);  // typing has begun
            clock += 20000, ab.render(), clock += 20000, ab.render();
            ab.resize(110, 40);
            std::string ao = ab.render();  // drawn whole
            assert(has(ao, "the lite iSekur, on an ESP32-S3") && has(ao, "Gerardo Canosa"));
            std::string j = all(c.web_input("{\"t\":\"about\",\"buf\":1}"));
            assert(has(j, "\"t\":\"about\"") && has(j, "Gerardo Canosa") && has(j, "\"typed\":[7,"));
            assert(c.bufs[1].get() == a);  // under the first tab, and it stays there when a network moves
            c.exec(s->status, "/move 1"), assert(c.bufs[0].get() == c.home && c.bufs[1].get() == a);
            c.exec(a, "/clear"), c.exec(a, "/about"), c.exec(a, "/clear");
            for (int i = 0; i < 8; i++) c.print(a, LK::INFO, "keep " + std::to_string(i));
            clock += 3500, c.about_anim(), clock += 500, c.about_anim();  // nothing drawn over what came after a /clear
            for (int i = 0; i < 8; i++) assert(a->lines[i].text == "keep " + std::to_string(i));
            c.select(c.home), c.close(a);
        }
        {  // /keys alone: the window; Enter learns a key for the row (Replace saves it), Esc closes
            Tui kt(c);
            c.select(c.home), kt.resize(110, 40), kt.input("/keys\r", 6);
            std::string o = kt.render();
            assert(has(o, " Keys ") && has(o, "next tab") && has(o, " Ctrl "));
            kt.input("\r", 1), kt.resize(110, 40), o = kt.render();  // (a diff only draws what changed: resize draws it whole) the first row that can change: next tab
            assert(has(o, "Press the new key for: next tab") && has(o, "waiting for a key"));
            kt.input("\x1b" "q", 2), kt.resize(110, 40), o = kt.render();  // Alt+Q
            assert(has(o, "New:  Alt+Q") && has(o, "Replace"));
            kt.input("\r", 1), assert(c.keymap()["M-q"] == "next_tab"), kt.resize(110, 40), assert(!has(kt.render(), "Press the new key"));
            kt.input("\x1b[B\r", 4), kt.input("q", 1);  // another row, the bare letter: refused
            kt.resize(110, 40), assert(has(kt.render(), "can't be bound on its own"));
            kt.input("\x1b", 1), kt.input("\x1b", 1), kt.resize(110, 40), assert(!has(kt.render(), " Keys "));
            c.exec(c.home, "/keys default next_tab");
        }
        {  // many tabs wrap onto more rows (up to 3), then the last row scrolls with a count of the hidden ones
            Tui wr(c);
            c.cfg["general"]["tab_bar_position"] = "top";
            for (int i = 0; i < 14; i++) c.open(s, BT::CHANNEL, "#wrap" + std::to_string(i));
            c.select(c.find(s, "#wrap0")), wr.resize(60, 24);
            std::string o = wr.render();
            assert(has(o, "#wrap0") && has(o, "5\u203a"));  // three rows; the last scrolls: 5 are past its right edge
            c.select(c.find(s, "#wrap13")), wr.resize(60, 24), o = wr.render();
            assert(has(o, "#wrap13") && has(o, "\u2039"));  // the active one stays in view; some are past the left
            for (int i = 0; i < 14; i++) c.close(c.find(s, "#wrap" + std::to_string(i)));
        }
        {  // /set alone: the settings window; a search, a toggle (applied and kept), Del back to the default, q closes
            Tui sw(c);
            c.select(c.home), sw.resize(120, 40);
            sw.input("/set\r", 5);
            std::string o = sw.render();
            assert(has(o, " Settings ") && has(o, "Identity") && has(o, "Look") && has(o, "own_nick_color"));
            sw.input("/", 1), sw.input("own_nick", 8), sw.input("\r", 1), o = sw.render();
            assert(has(o, "own_nick_color") && !has(o, "scrollback"));
            std::string was = c.opt("general", "own_nick_color");
            sw.input(" ", 1), assert(c.opt("general", "own_nick_color") != was);
            sw.input("d", 1), assert(c.opt("general", "own_nick_color") == was || c.cfg["general"].count("own_nick_color") == 0);
            sw.input("q", 1), assert(!has(sw.render(), " Settings "));
            sw.input("/servers\r", 9), assert(has(sw.render(), " Settings "));
            sw.input("q", 1);
            // the mouse: the window is 110x34 at (5,3); the search line is row 5, the lists start at row 7 (1-based in a report)
            sw.input("/set\r", 5), sw.render();
            sw.input("\x1b[<0;20;5M", 10), sw.input("own_nick", 8), sw.input("\r", 1);  // a click on the search line, then typing
            o = sw.render(), assert(has(o, "own_nick_color") && !has(o, "scrollback"));
            std::string was2 = c.opt("general", "own_nick_color");
            clock += 1000, sw.input("\x1b[<0;50;8M", 11), assert(c.opt("general", "own_nick_color") == was2);  // one click: picks the key
            clock += 100, sw.input("\x1b[<0;50;8M", 11), assert(c.opt("general", "own_nick_color") != was2);  // two: edits it (switches the on/off)
            sw.input("\x1b[<65;50;8M", 12), sw.input("\x1b[<64;50;8M", 12);  // the wheel: moves, nothing breaks
            sw.input("b", 1), assert(!has(sw.render(), " Settings ") && c.active == c.home);  // b: the window gives way to /backup's questions
        }
        c.exec(b, "/typing"), assert(!c.on("general", "typing_effect") && b->quiet == 0 && c.find(s, "#jf")->quiet == 's');
        {  // Ctrl+C's palette: arrows pick the text color, Tab the background, Ctrl+B bold, Enter puts it; Esc takes a lone code back out
            Tui pl(c);
            c.select(b), pl.resize(100, 30);
            pl.input("x\x03", 2), assert(has(pl.render(), " Color "));
            for (int i = 0; i < 4; i++) pl.input("\x1b[C", 3);  // none, then 00..03: green
            pl.input("\t", 1), pl.input("\x1b[C", 3), pl.input("\x02", 1), pl.resize(100, 30), assert(has(pl.render(), "text green · bg white"));  // resize: drawn whole
            pl.input("\rhi", 3), pl.resize(100, 30);
            std::string o = pl.render();
            assert(!has(o, " Color ") && has(o, "x␂␃03,00hi"));
            Tui p2(c);
            p2.resize(100, 30), p2.input("\x03", 1), p2.input("\x1b", 1), assert(!has(p2.render(), " Color ") && !has(p2.render(), "␃"));
            p2.input("\x03" "4", 2), p2.resize(100, 30), assert(has(p2.render(), "text red"));  // typed digits move the highlight
            p2.input("\x1b[6~", 4), p2.resize(100, 30), assert(has(p2.render(), "Fewer colors"));  // PgDn: the other 83
            p2.input("\x1b[B\x1b[B\x1b[B", 9), p2.resize(100, 30), assert(has(p2.render(), "text 34"));  // 4, 12, then down the hues: 22, 34
            p2.input("\r", 1), p2.input("\x15\x03" "7", 3), p2.input("\x1b[5~", 4), p2.resize(100, 30), o = p2.render(), assert(has(o, "More colors") && has(o, "text orange"));
            p2.input("\x15\x03" "88", 4), p2.resize(100, 30), o = p2.render(), assert(has(o, "text 88 ") && has(o, "Fewer colors"));  // typed past 15: shown
            // a click on a color only picks it (the box stays), OK puts it in; at 100x30 the box is rows 21-28 from column 0
            Tui pm(c);
            pm.resize(100, 30), pm.input("\x03", 1), pm.render(), pm.input("\x1b[<0;19;24M", 11), pm.resize(100, 30), o = pm.render();
            assert(has(o, " Color ") && has(o, "text red"));
            pm.input("\x1b[<0;31;28M", 11), pm.resize(100, 30), o = pm.render(), assert(!has(o, " Color ") && has(o, "␃04"));
            // the suggestion list: Down highlights, Tab takes it; a line brought back from history has none, Up goes on through history
            Tui sg(c);
            c.select(c.home), sg.resize(100, 30);
            sg.input("/jo", 3), sg.input("\x1b[B", 3), sg.input("\t", 1), sg.resize(100, 30), assert(has(sg.render(), "/join    "));  // the line, the cursor after its space
            sg.input("\x15/zzold\r/se\r", 12);  // /se: /set, /server... would list
            sg.input("\x1b[A", 3), sg.input("\x1b[A", 3), sg.resize(100, 30), assert(has(sg.render(), "/zzold"));
            // a bare setting name finds general's keys; a command typed in full, and its arguments, keep its usage shown
            sg.input("\x15/set tab", 10), sg.resize(100, 30), assert(has(plain(sg.render()), "general.tab_bar_position ="));
            sg.input("\x15/part", 7), sg.resize(100, 30), assert(has(sg.render(), "Leave a channel"));
            sg.input(" #x", 3), sg.resize(100, 30), assert(has(plain(sg.render()), "[#channel] [message]"));
            sg.input("\x15", 1);
            // what Tab makes of a line; the cursor inside it: the rest of the same word goes, other text stays, no second space
            struct { const char *in; int left; const char* want; } T[] = {
                {"/checkc", 0, "/checkconf "}, {"/checkconf", 4, "/checkconf "}, {"/checkc x", 2, "/checkconf x"}, {"/checkczz", 2, "/checkconf zz"}, {"/lock", 0, "/lock "},
                {"/tabst", 0, "/tabstats "}, {"/bstat", 0, "/tabstats "}, {"/web st", 0, "/web status "}, {"/keys set oth", 0, "/keys set other_pane "}, {"/set activ", 0, "/set general.activity "}, {"/set general.mouse of", 0, "/set general.mouse off"},
                {"/theme update nord-l", 0, "/theme update nord-light "}, {"/perform preset un", 0, "/perform preset undernet "}, {"/plugin set autoa", 0, "/plugin set autoaway "}, {"/help kickb", 0, "/help kickban "}};
            for (auto& x : T) {
                Tui k(c);
                k.resize(100, 30), k.input(x.in, strlen(x.in));
                for (int i = 0; i < x.left; i++) k.input("\x1b[D", 3);
                k.input("\t", 1);
                std::string o = plain(k.render()), want = std::string(x.want);
                if (!has(o, want)) fprintf(stderr, "Tab on %s\n", x.in);
                assert(has(o, want) && !has(o, want + (want.back() == ' ' ? "x" : " x")));
            }
            // the usage stays over the list; a click takes a row, not the usage's; your aliases are listed, a password in one isn't
            c.exec(b, "/alias zzhi /msg NickServ IDENTIFY hunter2 && /me waves");
            {
                Tui k(c);
                k.resize(100, 30), k.input("/zzh", 4), o = plain(k.render()), assert(has(o, "/zzhi") && has(o, "********") && has(o, "waves") && !has(o, "hunter2"));
                k.input("\x15/web ", 6), k.resize(100, 30), o = plain(k.render()), assert(has(o, "/web [status|start|stop|restart|app]") && has(o, "restart"));
                k.input("\x1b[<0;50;23M", 11), k.resize(100, 30), assert(has(plain(k.render()), "/web [status"));  // the usage: read, not taken
                k.input("\x1b[<0;50;24M", 11), k.resize(100, 30), o = plain(k.render()), assert(has(o, "/web status "));
            }
            {  // the page asks for the names; the board's commands and your aliases are its list
                auto ask = [&](const char* cmd, const char* before) { return c.web_input("{\"t\":\"args\",\"buf\":" + std::to_string(b->id) + ",\"key\":\"k 1\",\"cmd\":\"" + cmd + "\",\"before\":\"" + before + "\"}").at(0); };
                assert(ask("server", "del").rfind("{\"t\":\"args\",\"key\":\"k 1\",\"list\":[[\"" + s->name + "\",\"", 0) == 0 && ask("restore", "") == "{\"t\":\"args\",\"key\":\"k 1\",\"list\":[]}");
                assert(has(ask("plugin", "set autoaway"), "[\"enabled\",") && has(ask("alias", "del"), "\"zzhi\"") && !has(ask("alias", ""), "hunter2"));
                assert(has(c.web_cmds(), "[\"zzhi\",\"\",\"alias: /msg NickServ IDENTIFY ******** && /me waves\",\"\"]"));
            }
            for (const char* x : {"/alias", "/alias zzhi", "/set perform /msg X login me hunter2", "/set perform", "/set"}) {  // nor in what these say, in the chat, the first tab or the status bar
                std::string net = "/set server." + s->name + ".", cmd = x;
                long long bn = b->added, hn = c.home->added;
                c.exec(b, cmd.rfind("/set p", 0) == 0 ? net + cmd.substr(5) : cmd);
                std::string said = c.flash;
                for (long long i = std::max(bn, b->added - (long long)b->lines.size()); i < b->added; i++) said += b->lines[b->lines.size() - (b->added - i)].text;
                for (long long i = std::max(hn, c.home->added - (long long)c.home->lines.size()); i < c.home->added; i++) said += c.home->lines[c.home->lines.size() - (c.home->added - i)].text;
                assert(has(said, "********") && !has(said, "hunter2"));
            }
            c.cfg["server." + s->name].erase("perform");
            c.exec(b, "/alias del zzhi");
            {  // the field being typed: marked in the usage, with the fixed words that fit (as in iSekur; web/index.html usageAt() is the same)
                auto ua = [](const char* cmd, const char* args) {
                    std::string u = find_command(cmd)->usage, o;
                    UsageAt a = usage_at(u, args);
                    for (auto& [x, y] : a.at) o += (o.empty() ? "" : ",") + u.substr(x, y - x);
                    if (a.bad) o += "!";
                    for (auto& w : a.opts) o += " " + w;
                    return o;
                };
                assert(ua("kick", "") == "#channel,nick" && ua("kick", "#a") == "#channel" && ua("kick", "bo") == "nick" && ua("kick", "#a bo") == "nick" && ua("kick", "bob be") == "reason");
                assert(ua("msg", "bob hi") == "text" && ua("msg", "bob hi all") == "" && ua("server", "del x") == "name" && ua("server", "x.org 66") == "port" && ua("server", "x.org -name a") == "name");
                assert(ua("web", "") == "status|start|stop|restart|app status start stop restart app" && ua("web", "foo") == "status|start|stop|restart|app!" && ua("web", "start") == "status|start|stop|restart|app");
                assert(ua("ignore", "-pc") == "-pcntidjkx" && ua("statusbar", "cpu o") == "on|off on off" && ua("op", "a b c") == "nick" && ua("clear", "x") == "");
                std::ofstream dump("../build-host/usage.txt");  // every usage, whatever is typed: the marks are inside it
                for (auto& k : COMMANDS)
                    for (const char* a : {"", "x", "#x", "-", "- -", "on ", "o", "a b c d ", "del ", "del x", "add x y", "+o", "] [", "|", "10", "-w x", "\"net"}) {
                        UsageAt u = usage_at(k.usage, a);
                        dump << k.usage << '\t' << a << '\t';
                        for (auto& [x, y] : u.at) assert(x < y && y <= strlen(k.usage)), dump << x << ',' << y << ' ';
                        dump << '\t' << u.bad << '\t';
                        for (auto& w : u.opts) dump << w << ' ';
                        dump << '\n';
                    }
            }
            {  // "it's done": the first tab and the status bar for 4 s, no mark on that tab, nothing in the chat; an error stays there
                c.home->activity = 0;
                long long bn = b->added, hn = c.home->added;
                std::vector<std::string> sent_;
                auto was = c.cast;
                c.cast = [&](const std::string& m) { sent_.push_back(m); };
                c.exec(b, "/hilight add zzword"), assert(b->added == bn && c.home->added == hn + 1 && !c.home->activity && has(c.flash, "Highlighting zzword"));
                assert(std::any_of(sent_.begin(), sent_.end(), [](auto& m) { return m.rfind("{\"t\":\"flash\",\"x\":\"Highlighting zzword", 0) == 0; }));
                c.cast = was;
                Tui k(c);
                k.resize(100, 30), assert(has(plain(k.render()), "[Highlighting zzword"));
                clock += 5000, c.tick(), k.resize(100, 30), assert(c.flash.empty() && !has(plain(k.render()), "[Highlighting zzword"));
                c.exec(b, "/hilight del zzword"), c.exec(b, "/hilight nope"), assert(b->added == bn + 1 && b->lines.back().kind == LK::ERROR);
            }
            // a right click: the console tab's menu, then a nick's; Esc closes, a click on an item runs it
            c.select(b);
            Tui rc(c);
            rc.resize(100, 30), rc.render();
            rc.input("\x1b[<2;3;2M", 9), assert(has(rc.render(), "Servers"));
            rc.input("\x1b", 1), assert(!has(rc.render(), "Servers"));
            bool nick_menu_shown = false;
            for (int y = 3; y < 9 && !nick_menu_shown; y++) {
                rc.input(("\x1b[<2;95;" + std::to_string(y) + "M").c_str(), 12);
                nick_menu_shown = has(rc.render(), "Whois");
                if (!nick_menu_shown) rc.input("\x1b", 1);
            }
            assert(nick_menu_shown);
            rc.input("\x1b", 1), assert(!has(rc.render(), "Whois"));
            c.select(b);
        }
        feed(":carol!u@h PRIVMSG #auto :plain\r\n"), assert(!b->lines.back().typed_at);
        // /fold: the network's tabs out of the list
        c.exec(b, "/fold"), assert(s->status->collapsed && c.active == b && has(c.web_buf(s->status, false), "\"fold\":1"));  // as iSekur: you stay where you are
        {
            c.exec(b, "/set general.tab_bar_position left");
            Tui fo(c);
            fo.resize(100, 30);
            std::string o = fo.render();
            int hid = 0;
            for (auto& x : c.bufs) hid += x->srv == s && x.get() != s->status;
            assert(has(o, " +" + std::to_string(hid)) && !has(o, "\u251c") && !has(o, "\u2514"));  // a tab's row: "3 ├ #auto"
            c.exec(s->status, "/set general.nicklist_side left"), c.exec(s->status, "/set general.timestamp_align right"), c.exec(s->status, "/fold"), c.select(b);
            o = fo.render(), assert(has(o, "\u251c") || has(o, "\u2514"));
            c.exec(b, "/set general.nicklist_side right"), c.exec(b, "/set general.timestamp_align left"), c.exec(b, "/set general.tab_bar_position top");
        }
        // the webchat's fold arrow, and the network's menu
        std::string sid = std::to_string(s->status->id);
        c.web_input("{\"t\":\"fold\",\"buf\":" + sid + "}"), assert(s->status->collapsed);
        assert(has(all(c.web_input("{\"t\":\"menu\",\"buf\":" + sid + "}")), "Show its channels"));
        c.web_input("{\"t\":\"fold\",\"buf\":" + sid + "}"), assert(!s->status->collapsed), c.select(b);
        // /lock: set, the box in the console and the webchat, idle, /exit behind it, off
        c.exec(b, "/lock off"), assert(has(b->lines.back().text, "already off"));
        c.exec(b, "/lock"), c.exec(b, "abc"), assert(b->lines.back().kind == LK::ERROR && !c.lock_on());
        c.exec(b, "/lock"), c.exec(b, "hunter22"), c.exec(b, "hunter2x"), assert(has(b->lines.back().text, "don't match") && !c.lock_on());
        web.clear(), c.exec(b, "/lock"), c.exec(b, "hunter22"), c.exec(b, "hunter22");
        assert(c.lock_on() && c.locked && has(all(web), "{\"t\":\"lock\",\"on\":true") && c.cfg["general"]["lock_password_hash"].rfind("pbkdf2$sha256$", 0) == 0);
        assert(c.web_snapshot().size() == 1 && has(c.web_snapshot()[0], "\"t\":\"lock\""));
        size_t nb = b->lines.size();
        c.web_input("{\"t\":\"input\",\"buf\":" + std::to_string(b->id) + ",\"text\":\"/clear\"}"), assert(b->lines.size() == nb);  // nothing goes in while locked
        web.clear(), c.web_input("{\"t\":\"unlock\",\"pass\":\"nope\"}"), assert(c.locked && c.lock_msg == "Wrong password" && has(all(web), "Wrong password"));
        web.clear(), c.web_input("{\"t\":\"unlock\",\"pass\":\"hunter22\"}"), assert(!c.locked && has(all(web), "\"on\":false") && has(all(web), "\"t\":\"active\""));
        {
            Tui lt(c);
            c.cfg["screensaver"]["on_lock"] = "off", lt.resize(80, 24), c.set_lock(true);
            std::string o = lt.render();  // the box is still dropping in: nothing of the session shows, whatever it is
            assert(!has(o, "hi there"));
            clock += 1000, o = lt.render();
            assert(has(o, "iSekur is locked") && !has(o, "hi there"));
            lt.input("hunter2", 7), o = lt.render(), assert(has(o, "*******")), lt.input("2\r", 2), assert(!c.locked);
            c.web_input("{\"t\":\"lock\",\"buf\":" + std::to_string(b->id) + "}"), assert(c.locked);  // Alt+S in the webchat
            lt.input("\x1bs", 2), lt.input("hunter22\r", 9), assert(!c.locked);
            lt.input("\x1bs", 2), assert(c.locked), lt.input("hunter22\r", 9);  // Alt+S in the console
        }
        c.exec(b, "/set general.lock_idle 1"), c.poke(), clock += 30000, c.lock_tick(), assert(!c.locked);
        clock += 31000, c.lock_tick(), assert(c.locked), c.unlock("hunter22"), assert(!c.locked);
        {
            Tui ex(c);
            ex.resize(80, 24), ex.render();
            clock += 60000, c.take(s);
            c.exec(b, "/exit bye now"), assert(s->want);  // the lock password first
            c.exec(b, "hunter22"), assert(!s->want && has((clock += 60000, all(c.take(s))), "QUIT :bye now"));
            ex.render(), assert(ex.quit);
            s->want = true;
        }
        c.exec(b, "/lock off"), c.exec(b, "wrong"), assert(c.lock_on()), c.exec(b, "/lock off"), c.exec(b, "hunter22"), assert(!c.lock_on());
        c.exec(b, "/set general.lock_idle 0");
        // /unsplit, /save, /checkconf, /reload
        c.exec(b, "/split 1"), assert(c.split_buf), c.exec(b, "/unsplit"), assert(!c.split_buf);
        c.save = false, c.exec(b, "/save"), assert(c.save);
        c.exec(b, "/checkconf"), assert(b->lines.back().text == "No problems found in the settings");
        c.cfg["general"]["nick_width"] = "99", c.cfg["general"]["bogus"] = "1", c.exec(b, "/checkconf");
        assert(has(b->lines.back().text, "2 problems") && has(b->lines[b->lines.size() - 3].text + b->lines[b->lines.size() - 2].text, "general.nick_width = 99"));
        std::string kept = ini_write(c.cfg);
        c.cfg_load = [&] { return kept; };
        c.cfg["general"].erase("bogus"), c.cfg["general"].erase("nick_width"), kept = ini_write(c.cfg);
        c.cfg["general"]["theme"] = "nord", c.exec(b, "/reload"), assert(c.opt("general", "theme") != "nord" && has(c.home->lines.back().text, "Reloaded"));
        c.cfg_load = nullptr;
        c.exec(b, "/tabstats"), assert(b->lines.back().text.rfind("iSekur Stats: ", 0) == 0 && has(b->lines.back().text, " channels, ") && has(b->lines.back().text, "1 main"));
        c.exec(b, "/tabstats -yes"), assert(has((clock += 60000, all(c.take(s))), "PRIVMSG #auto :iSekur Stats: "));
        // the standard replies show; sasl_fail_disconnect
        feed(":x FAIL JOIN CHANNEL_FULL #big :It's full\r\n"), assert(b->lines.back().text == "JOIN: It's full (CHANNEL_FULL #big)");
        s->state = SS::REGISTERING, c.exec(c.home, "/set server.ex.sasl_fail_disconnect on"), feed(":x 904 me_ :SASL failed\r\n");
        assert(!s->want && has((clock += 60000, all(c.take(s))), "QUIT")), s->state = SS::CONNECTED, s->want = true, c.exec(c.home, "/set server.ex.sasl_fail_disconnect \"\"");
        // own_nick_color, the webchat's look
        Theme nord;
        assert(load_theme("nord", nord) && nord.self_nick >= 0 && std::find(nord.nicks.begin(), nord.nicks.end(), nord.self_nick) == nord.nicks.end());
        c.exec(b, "/set general.web_tree_width 300"), c.exec(b, "/set general.web_tree_width 90"), assert(b->lines.back().kind == LK::ERROR);
        assert(has(c.web_theme(), "\"treew\":\"300\"") && has(c.web_theme(), "\"tsa\":\"left\""));
        assert(has(c.web_theme(), "\"compact\":\"off\"")), c.exec(b, "/set general.web_compact on"), assert(has(c.web_theme(), "\"compact\":\"on\"")), c.exec(b, "/set general.web_compact off");
        c.web_input("{\"t\":\"font\",\"d\":\"1\",\"buf\":" + std::to_string(b->id) + "}"), assert(c.opt("general", "web_font_size") == "17");
        c.cfg["general"]["web_font_size"] = "22", c.web_input("{\"t\":\"font\",\"d\":\"1\",\"buf\":" + std::to_string(b->id) + "}"), assert(c.opt("general", "web_font_size") == "23");
        assert(!c.value_err("general", "web_font_size", "41").empty() && c.value_err("general", "web_font_size", "40").empty());
        // log_keep, check_updates
        assert(keep_days("30") == 30 && keep_days("2w") == 14 && keep_days("6m") == 180 && keep_days("1y") == 365 && keep_days("0") == 0);
        assert(keep_days("x") < 0 && keep_days("3q") < 0 && keep_days("12dd") < 0 && keep_days("") < 0);
        assert(ver_newer("0.2.0-esp32", "0.1.0-esp32") && ver_newer("0.10.0", "0.9.9") && !ver_newer("0.1.0-esp32", "0.1.0-esp32") && !ver_newer("junk", "0.1.0"));
        std::string peeked;
        c.ota_peek = [&](const std::string& u) { peeked = u; };
        c.exec(c.home, "/set general.check_updates off"), c.update_at = 0, c.update_tick(), assert(peeked.empty());  // off: nothing is fetched
        c.exec(c.home, "/set general.check_updates on"), c.update_tick();                                           // on, by default this project's release
        assert(peeked == "https://github.com/gcanosa/isekur-esp32/releases/latest/download/isekur-esp32-n16r8.bin.version"), peeked.clear();
        c.exec(c.home, "/set update.url https://example.org/r/isekur-esp32-n16r8.bin"), clock += 200000, c.update_tick();
        assert(peeked == "https://example.org/r/isekur-esp32-n16r8.bin.version");
        peeked.clear(), c.update_tick(), assert(peeked.empty());  // once a day
        c.update_seen("0.9.0-esp32\n"), assert(c.update_ver == "0.9.0-esp32" && has(c.home->lines.back().text, "0.9.0-esp32 is out"));
        c.update_seen("0.0.1"), assert(c.update_ver.empty());
        c.ota_peek = nullptr, c.exec(c.home, "/set update.url \"\"");
        c.exec(c.home, "/set log_keep 2w"), assert(c.opt("general", "log_keep") == "2w"), c.exec(c.home, "/set log_keep soon"), assert(c.home->lines.back().kind == LK::ERROR);
        c.exec(c.home, "/set log_keep 0");
        assert(help_has("oper") && help_has("fold") && help_has("register"));
    }
    {  // nick completion's order: named by you (newest first), then who highlighted you, then who spoke; the rest go by name
        Buffer nb;
        auto say = [&](const char* n, const char* t, bool self, bool hl) { Line l{0, LK::MSG, n, t}; l.self = self, l.hilight = hl; nb.lines.push_back(l); };
        say("Zed", "hi all", false, false), say("me", "thanks Carol", true, false), say("Bob", "me: look", false, true);
        say("Amy", "lol", false, false), say("me", "alice: sure", true, false), say("Carol", "ok", false, false);
        auto rk = nick_rank(nb);
        assert(rk.at("alice") < rk.at("carol") && rk.at("carol") < rk.at("bob") && rk.at("bob") < rk.at("amy") && rk.at("amy") < rk.at("zed") && !rk.count("dave"));
    }
    {  // /web and /bnc
        std::string restarted;
        int applied = 0;
        c.serve_state = [](const std::string& w) { return w == "web" ? std::string("listening on https port 443, 1 browser") : std::string(); };
        c.serve_restart = [&](const std::string& w) { restarted = w; };
        c.web_apply = c.bnc_apply = [&] { applied++; };
        c.exec(c.home, "/web"), assert(has(c.home->lines.back().text, "Webchat on https://"));
        c.exec(c.home, "/web stop"), assert(!c.on("web", "enabled") && applied == 1);
        c.exec(c.home, "/web restart"), assert(c.home->lines.back().kind == LK::ERROR && restarted.empty());
        c.exec(c.home, "/web start"), c.exec(c.home, "/web restart"), assert(c.on("web", "enabled") && restarted == "web" && applied == 2);
        c.exec(c.home, "/bnc start"), assert(c.on("bnc", "enabled") && applied == 3);
        auto bc = std::make_shared<BncClient>();
        bc->on = true, bc->user = "me", bc->net = "ex", bc->ip = "10.0.0.9";
        c.bnc_add(bc), c.exec(c.home, "/bnc"), assert(has(c.home->lines.back().text, "10.0.0.9  ex as me"));
        c.hash_pw = [](const std::string& p) { return "pbkdf2$sha256$1$s$" + p; };
        c.exec(c.home, "/bnc password"), assert(c.ask_buf == c.home);
        c.exec(c.home, "short"), assert(c.cfg["bnc"]["password_hash"].empty() && c.home->lines.back().kind == LK::ERROR);
        c.exec(c.home, "/bnc password"), c.exec(c.home, "a-long-bouncer-pw"), assert(c.cfg["bnc"]["password_hash"] == "pbkdf2$sha256$1$s$a-long-bouncer-pw");
        c.exec(c.home, "/bnc password off"), assert(!c.cfg["bnc"].count("password_hash"));
        c.exec(c.home, "/bnc stop"), assert(!c.on("bnc", "enabled") && bc->done);
        c.bnc_drop(bc->id), c.hash_pw = nullptr, c.serve_state = nullptr, c.serve_restart = nullptr, c.web_apply = c.bnc_apply = nullptr;
    }
    {  // /theme install|update|remove from a catalog
        std::string ocean = "[colors]\ndefault = #c0d0e0 #001020\n[nicks]\npalette = #ff0000 #00ff00\n", bad = "[colors]\ndefault = red\n";
        auto hx = [](const std::string& r) { std::string o; char t[3]; for (unsigned char ch : r) snprintf(t, 3, "%02x", ch), o += t; return o; };
        std::map<std::string, std::string> net = {
            {"https://cat.example/index.json", "[{\"name\":\"ocean\",\"file\":\"themes/ocean.theme\",\"sha256\":\"" + hx(sha256(ocean)) + "\",\"description\":\"blue {x}\"},"
                                               "{\"name\":\"evil\",\"sha256\":\"00\"},{\"name\":\"nord\",\"sha256\":\"00\"}]"},
            {"https://cat.example/themes/ocean.theme", ocean}, {"https://cat.example/themes/evil.theme", bad}};
        c.get_file = [&](const std::string& u, size_t, std::function<void(bool, const std::string&)> done) { done(net.count(u) > 0, net.count(u) ? net[u] : ""); };
        c.exec(c.home, "/set theme_url https://cat.example");
        c.exec(c.home, "/theme available"), assert(has(c.home->lines[c.home->lines.size() - 2].text, "ocean: blue {x}"));
        c.exec(c.home, "/theme install evil"), assert(has(c.home->lines.back().text, "checksum doesn't match") && user_themes.empty());
        c.exec(c.home, "/theme install nord"), assert(has(c.home->lines.back().text, "comes with the firmware"));
        c.exec(c.home, "/theme install ocean"), assert(c.theme.name == "ocean" && c.themes_save && has(user_themes, "%%ocean\n" + ocean));
        assert(theme_names().size() == 49 && c.theme.get("default").bg == 0x001020);
        c.exec(c.home, "/theme update"), assert(has(c.home->lines.back().text, "up to date"));
        ocean += "[layout]\nnick_width = 10\n", net["https://cat.example/themes/ocean.theme"] = ocean;
        net["https://cat.example/index.json"] = "[{\"name\":\"ocean\",\"sha256\":\"" + hx(sha256(ocean)) + "\"}]";
        clock += 400000, c.exec(c.home, "/theme update"), assert(has(c.home->lines.back().text, "ocean is updated") && c.theme.lay("nick_width", "") == "10");
        {  // made for a newer iSekur: said, and the theme you have stays
            std::string was = user_themes, newer = ocean + "[layout]\nhologram = on\n";
            net["https://cat.example/themes/ocean.theme"] = newer, net["https://cat.example/index.json"] = "[{\"name\":\"ocean\",\"sha256\":\"" + hx(sha256(newer)) + "\"}]";
            clock += 400000, c.exec(c.home, "/theme update");
            assert(has(c.home->lines.back().text, "needs a newer iSekur") && user_themes == was && has(c.web_themecat(), "\"newer\":[\"ocean\"]"));
            net["https://cat.example/themes/ocean.theme"] = ocean, net["https://cat.example/index.json"] = "[{\"name\":\"ocean\",\"sha256\":\"" + hx(sha256(ocean)) + "\"}]";
            clock += 400000, c.exec(c.home, "/theme update");
        }
        c.exec(c.home, "/theme remove ocean"), assert(user_themes.empty() && c.theme.name == "default" && theme_names().size() == 48);
        c.exec(c.home, "/theme remove nord"), assert(c.home->lines.back().kind == LK::ERROR);
        {  // /theme alone in a terminal: the picker; arrows preview, Esc goes back, Enter keeps
            std::string had = c.theme.name;
            Tui p(c);
            p.resize(100, 30), p.input("/theme\r", 7);
            assert(has(p.render(), "filter: "));
            p.input("nord", 4), assert(c.theme.name == "nord" && c.opt("general", "theme") == had);
            p.input("\x1b", 1), p.input("\x1b", 1), assert(c.theme.name == had);
            p.input("/theme\r", 7), p.input("nord\r", 5), assert(c.opt("general", "theme") == "nord" && c.theme.name == "nord");
            p.input("/theme\r", 7), p.input("ocean", 5), p.resize(101, 30), assert(has(p.render(), "Enter install"));
            p.input("\r", 1), assert(c.theme.name == "ocean");  // Enter on the catalog's: installed
            p.input("/theme\r", 7), p.input("\x1b[3~", 4), p.input("y", 1), assert(user_themes.empty() && c.theme.name == "default");
            p.resize(20, 6), p.render(), p.input("\x1b", 1);
            // "/theme xx": the names containing it listed, the active one marked; Up and Enter take one
            c.exec(c.home, "/set theme nord"), p.resize(100, 30), p.input("\x15/theme nor", 11);
            std::string o = (p.resize(101, 30), p.render());
            assert(has(o, "nord-light") && has(o, "(current)"));
            p.input("\x1b[A", 3), p.input("\r", 1), p.input("\r", 1), assert(c.opt("general", "theme") == "nord-light");
            p.input("/theme ", 7), p.resize(100, 30), assert(has(p.render(), " more"));
            p.input("\t", 1), p.input("\r", 1), assert(c.opt("general", "theme") == theme_names()[0]);
            p.input("\x15", 1);
            c.exec(c.home, "/set theme " + had);
        }
        // the webchat's picker: the catalog's themes, install and remove from it
        std::string hid = std::to_string(c.home->id), tc = all(c.web_input("{\"t\":\"theme_cat\",\"buf\":" + hid + "}"));
        assert(has(tc, "\"avail\":[\"ocean\"]") && has(tc, "\"st\":\"ok\"") && has(tc, "\"shots\":\"https://cat.example/screenshots/\"") && has(tc, "\"mine\":[]"));
        web.clear(), c.web_input("{\"t\":\"theme_install\",\"buf\":" + hid + ",\"name\":\"ocean\"}"), assert(c.theme.name == "ocean");
        assert(has(all(web), "\"mine\":[\"ocean\"]") && has(all(web), "\"rm\":{\"ocean\":"));
        web.clear(), c.web_input("{\"t\":\"theme_remove\",\"buf\":" + hid + ",\"name\":\"ocean\"}"), assert(user_themes.empty() && has(all(web), "\"mine\":[]"));
        c.get_file = nullptr, c.exec(c.home, "/set theme_url \"\"");
    }
    {  // the console: tabs on top, 256 colors, cursor, bell, paste_confirm, complete_suffix, levels
        Tui t(c);
        auto in = [&](const std::string& x) { t.input(x.data(), x.size()); };
        t.resize(100, 30), c.select(b);
        c.exec(c.home, "/set tab_bar_position top"), c.exec(c.home, "/set colors 256"), c.exec(c.home, "/set cursor off");
        std::string o = t.render();
        assert(has(o, "38;5;") && !has(o, "38;2;") && !has(o, "\x1b[?25h") && has(o, " 0:CMD ") && has(o, " 1:"));
        c.exec(c.home, "/set tab_bar_position foo"), assert(c.home->lines.back().kind == LK::ERROR);
        c.exec(c.home, "/set nick_width 30"), assert(c.home->lines.back().kind == LK::ERROR);
        c.exec(c.home, "/set cpu_levels 90 50 10"), assert(c.home->lines.back().kind == LK::ERROR);
        in("\x1b[<0;3;2M"), assert(c.active == c.home);  // a click on the top row's first tab
        c.exec(c.home, "/set tab_bar_position right"), c.exec(c.home, "/set tab_bar_width 14"), c.select(b), t.render();
        in("\x1b[<0;3;2M"), assert(c.active == b), in("\x1b[<0;90;2M"), assert(c.active == c.home);  // the list is at the right now, 14 wide
        c.exec(c.home, "/set tab_bar_width \"\""), c.select(b), t.render();
        feed(":carol!u@h PRIVMSG me :psst\r\n"), assert(has(t.render(), "\a"));
        c.exec(c.home, "/set bell_notifications off"), feed(":carol!u@h PRIVMSG me :again\r\n"), assert(!has(t.render(), "\a"));
        c.exec(c.home, "/set send_typing off"), c.select(b), t.render(), c.take(s);
        in("\x1b[200~one\r\ntwo\r\x1b[201~"), in("\r");
        assert(all(c.take(s)) == "PRIVMSG #auto :one\r\nPRIVMSG #auto :two\r\n");
        clock += 10000, c.take(s), c.exec(c.home, "/set paste_confirm 1"), c.select(b), c.take(s);  // flood control: tokens back; select's MARKREAD goes (only when the real clock ticked)
        in("\x1b[200~a\nb\nc\x1b[201~\r"), assert(has(t.render(), "Send 3 lines") && c.take(s).empty());
        in("n"), assert(c.take(s).empty() && has(t.render(), "a\u2424b\u2424c")), in("\r"), assert(has(t.render(), "Send 3 lines"));
        in("y"), assert(all(c.take(s)) == "PRIVMSG #auto :a\r\nPRIVMSG #auto :b\r\nPRIVMSG #auto :c\r\n");
        feed(":bobby!u@h JOIN #auto\r\n"), c.exec(c.home, "/set complete_suffix ,"), c.select(b), t.render(), in("bo\t"), assert(has(t.render(), "bobby,"));
        in("\x15"), c.exec(c.home, "/set complete_suffix off"), in("bo\t"), assert(!has(t.render(), "bobby,")), in("\x15");
        c.bar_part = [](const std::string& p) { return p == "cpu" ? std::string("cpu 95%\t95") : std::string(); };
        c.exec(c.home, "/set statusbar cpu"), c.exec(c.home, "/set colors truecolor"), c.select(b);
        RGB red = c.theme.el.count("status_crit") ? c.theme.get("status_crit").fg : 0xcd3131;  // past 90
        o = t.render(), assert(has(o, "cpu 95%") && !has(o, "\t95") && has(o, "38;2;" + std::to_string(red >> 16) + ";" + std::to_string(red >> 8 & 255) + ";" + std::to_string(red & 255)));
        { char hx[16]; snprintf(hx, sizeof hx, "#%06x", (unsigned)red); assert(has(c.web_stat(), "\"info\":[[[\"cpu 95%\",\"" + std::string(hx) + "\",\"\"]]]")); }  // the webchat's status line too
        c.bar_part = nullptr;
        for (const char* k : {"send_typing", "tab_bar_position", "colors", "cursor", "bell_notifications", "paste_confirm", "complete_suffix", "statusbar"}) c.exec(c.home, std::string("/set ") + k + " \"\"");
    }

    // netsplit / netjoin batches: one line per tab, the nick list still follows each QUIT and JOIN
    {
        feed(":s1!u@h JOIN #auto\r\n:s2!u@h JOIN #auto\r\n");
        feed(":x BATCH +ns netsplit hub.test leaf.test\r\n@batch=ns :s1!u@h QUIT :hub.test leaf.test\r\n@batch=ns :s2!u@h QUIT :hub.test leaf.test\r\n");
        assert(b->lines.back().text == "s2 (u@h) has joined #auto" && !b->nicks.count("s1"));  // nothing yet
        feed(":x BATCH -ns\r\n");
        assert(b->lines.back().text == "Netsplit hub.test <-> leaf.test: s1, s2 quit");
        feed(":x BATCH +nj netjoin hub.test leaf.test\r\n@batch=nj :s1!u@h JOIN #auto\r\n@batch=nj :s2!u@h JOIN #auto\r\n:x BATCH -nj\r\n");
        assert(b->nicks.count("s2") && b->lines.back().text == "Netsplit over hub.test <-> leaf.test: s1, s2 joined" && s->splits.empty());
        feed(":s1!u@h PART #auto\r\n:s2!u@h PART #auto\r\n");
        // SASL 3.2, sasl_mech auto: SCRAM where offered, else PLAIN; the board's certificate when only EXTERNAL fits
        std::string keep = s->cap_vals["sasl"];
        s->cap_vals["sasl"] = "PLAIN,SCRAM-SHA-256", assert(c.sasl_pick(s) == "SCRAM-SHA-256");
        s->cap_vals["sasl"] = "PLAIN", assert(c.sasl_pick(s) == "PLAIN");
        c.exec(c.home, "/set server.ex.tls_cert on");
        s->cap_vals["sasl"] = "EXTERNAL", assert(c.sasl_pick(s) == "EXTERNAL");
        s->cap_vals["sasl"] = "EXTERNAL,PLAIN", assert(c.sasl_pick(s) == "PLAIN");
        c.exec(c.home, "/set server.ex.tls_cert off");
        s->cap_vals["sasl"] = keep;
    }

    // accounts and hosts: extended-join, account-notify, account-tag, chghost, userhost-in-names, WHOX, invite-notify; cap-notify
    {
        feed(":x CAP me_ NEW :account-notify away-notify foo\r\n"), assert((clock += 60000, all(c.take(s))) == "CAP REQ :account-notify away-notify\r\n");
        feed(":x CAP me_ ACK :account-notify away-notify\r\n"), assert(s->caps.count("account-notify") && c.take(s).empty());  // late: nothing starts again
        feed(":x CAP me_ DEL :away-notify\r\n"), assert(!s->caps.count("away-notify"));
        for (const char* k : {"extended-join", "account-tag", "chghost", "userhost-in-names", "invite-notify"}) s->caps.insert(k);
        feed(":kim!ku@kh.example JOIN #auto kimacct :Kim Real\r\n");
        assert(b->nicks["kim"].account == "kimacct" && b->nicks["kim"].realname == "Kim Real" && b->nicks["kim"].host == "ku@kh.example" && b->lines.back().text == "kim (ku@kh.example) [kimacct] has joined #auto");
        feed(":kim!ku@kh.example JOIN #auto * :Kim Real\r\n"), assert(b->nicks["kim"].account.empty() && !has(b->lines.back().text, "["));
        feed(":kim!ku@kh.example ACCOUNT acc2\r\n"), assert(b->nicks["kim"].account == "acc2");
        feed(":kim!ku@kh.example ACCOUNT *\r\n"), assert(b->nicks["kim"].account.empty());
        feed("@account=tagged :kim!ku@kh.example PRIVMSG #auto :hi\r\n"), assert(b->nicks["kim"].account == "tagged");
        feed("@bot :kim!ku@kh.example PRIVMSG #auto :beep\r\n"), assert(b->nicks["kim"].bot);
        feed(":kim!ku@kh.example CHGHOST ku new.host\r\n");
        assert(b->nicks["kim"].host == "ku@new.host" && b->lines.back().kind == LK::HOST && b->lines.back().text == "kim changed host to ku@new.host");
        feed(":kim!ku@new.host SETNAME :Kimberly\r\n"), assert(b->nicks["kim"].realname == "Kimberly" && b->lines.back().text == "kim changed real name to Kimberly");
        feed(":bob!u@h INVITE zed #auto\r\n"), assert(b->lines.back().text == "bob invites zed to #auto");
        feed(":x 900 me_ me_!u@h myacct :You are now logged in as myacct\r\n"), assert(s->status->lines.back().text == "You are now logged in as myacct");
        feed(":x 734 me_ 100 nick :Monitor list is full\r\n"), assert(s->status->lines.back().kind == LK::ERROR && has(s->status->lines.back().text, "100 at most"));
        feed(":x 005 me_ WHOX BOT=B :are supported\r\n"), assert(s->whox && s->botflag == "B");
        feed(":me_!u@h JOIN #uh\r\n:x 353 me_ = #uh :@op1!ou@oh.example zed!z@zh\r\n"), clock += 60000, c.take(s), feed(":x 366 me_ #uh :End\r\n");
        Buffer* uh = c.find(s, "#uh");
        assert(uh->nicks["op1"].host == "ou@oh.example" && uh->nicks["zed"].host == "z@zh" && has(all(c.take(s)), "WHO #uh %tcuhnfar,777\r\n"));
        feed(":x 354 me_ 777 #uh ou oh.example op1 HB@ opacct :Op Real\r\n:x 315 me_ #uh :End of WHO\r\n");
        assert(uh->nicks["op1"].account == "opacct" && uh->nicks["op1"].realname == "Op Real" && uh->nicks["op1"].bot && !uh->nicks["op1"].away);
        assert(has(web.back() + c.web_buf(uh, true), "[\"@\",\"op1\",0,1,\"opacct\",\"Op Real\"]"));
        feed(":x RENAME #uh #uh2 :new name\r\n"), assert(uh->name == "#uh2" && c.find(s, "#uh2") == uh && uh->lines.back().text == "Channel #uh is now #uh2 (new name)");
        c.exec(uh, "/part"), feed(":me_!u@h PART #uh2\r\n");
        // /topic, /kick, /names with a channel; /bans letters; /ban alone
        c.exec(b, "/topic -delete"), c.exec(b, "/topic #other"), c.exec(b, "/topic #other new one"), c.exec(c.home, "/topic -delete");
        assert(has((clock += 60000, all(c.take(s))), "TOPIC #auto :\r\nTOPIC #other\r\nTOPIC #other :new one\r\n"));
        c.exec(c.home, "/kick #auto troll bye"), c.exec(s->status, "/kick #auto troll bye"), assert(has((clock += 60000, all(c.take(s))), "KICK #auto troll :bye\r\n"));
        c.exec(s->status, "/names #other"), assert(has((clock += 60000, all(c.take(s))), "NAMES #other\r\n"));
        c.exec(b, "/bans x"), assert(b->lines.back().kind == LK::ERROR);
        c.exec(b, "/bans e"), c.exec(b, "/ban"), assert(has((clock += 60000, all(c.take(s))), "MODE #auto +e\r\nMODE #auto +b\r\n"));
        b->nicks["me_"].prefix = "@", c.exec(b, "/kickban kim"), assert(has((clock += 60000, all(c.take(s))), "MODE #auto +b *!*@new.host\r\nKICK #auto kim\r\n"));
        // /ignore: by type, with a time, an exception, a nick's address
        c.exec(s->status, "/ignore -pc troll"), assert(c.opt("server.ex", "ignore") == "troll!*@*,pc");
        feed(":troll!u@h PRIVMSG #auto :ignored\r\n"), assert(b->lines.back().text != "ignored");
        feed(":troll!u@h NOTICE #auto :shown\r\n"), assert(b->lines.back().text == "shown");
        feed(":troll!u@h JOIN #auto\r\n"), assert(b->lines.back().kind == LK::JOIN);
        c.exec(s->status, "/ignore -j troll"), assert(c.opt("server.ex", "ignore") == "troll!*@*,j");  // again: replaces the types
        { size_t n = b->lines.size(); feed(":troll!u@h PART #auto\r\n"), assert(b->lines.size() == n); }
        c.exec(s->status, "/ignore -x -w kim!*@*"), c.exec(s->status, "/ignore -u2h -pc spam"), assert(has(c.opt("server.ex", "ignore"), "spam!*@*,pc=") && c.opt("general", "ignore") == "kim!*@*,x");
        feed(":spam!u@h PRIVMSG #auto :buy\r\n"), assert(b->lines.back().text != "buy");
        feed(":spam!u@h NOTICE #auto :fine\r\n"), assert(b->lines.back().text == "fine");
        c.exec(s->status, "/ignore -r spam"), feed(":spam!u@h PRIVMSG #auto :back\r\n"), assert(b->lines.back().text == "back");
        c.exec(s->status, "/ignore kim 2"), assert(has(c.opt("server.ex", "ignore"), "*!*@new.host"));
        c.exec(s->status, "/ignore -k rainbow"), feed(":rainbow!u@h PRIVMSG #auto :\x03" "04red\x0f text\r\n"), assert(b->lines.back().text == "red text");
        for (const char* x : {"*!*@new.host", "troll!*@*", "rainbow!*@*"}) c.exec(s->status, std::string("/unignore ") + x);
        c.exec(s->status, "/unignore -w kim!*@*"), assert(c.opt("server.ex", "ignore").empty() && c.opt("general", "ignore").empty());
        assert(ign_addr("kim", "~ku@host.example.org", 4) == "*!*@*.example.org" && ign_addr("kim", "ku@10.1.2.3", 3) == "*!*ku@10.1.2.*" && parse_span("1d12h") == 129600 && parse_span("90") == 5400);
        // /perform
        c.exec(s->status, "/perform add /msg Bot ident s3cret"), c.exec(s->status, "/perform add /mode me_ +x"), c.exec(s->status, "/perform");
        assert(c.opt("server.ex", "perform") == "/msg Bot ident s3cret && /mode me_ +x" && has(s->status->lines[s->status->lines.size() - 2].text, "1. /msg Bot ident ********"));
        c.exec(s->status, "/perform move 2 1"), c.exec(s->status, "/perform set 2 /msg Bot ident other"), assert(c.opt("server.ex", "perform") == "/mode me_ +x && /msg Bot ident other");
        c.exec(s->status, "/perform del 1"), assert(c.opt("server.ex", "perform") == "/msg Bot ident other");
        c.exec(s->status, "/perform /msg A b && /mode me_ +i"), assert(c.opt("server.ex", "perform") == "/msg A b && /mode me_ +i");
        c.exec(s->status, "/perform \"\""), assert(c.opt("server.ex", "perform").empty());
        for (const char* k : {"extended-join", "account-tag", "chghost", "userhost-in-names", "invite-notify", "account-notify"}) s->caps.erase(k);
    }

    // the plugins that were Lua: autosort, awaylog, seen, remind, pmguard, pasteguard, push
    {
        for (const char* p : {"autosort", "awaylog", "seen", "remind", "pmguard", "pasteguard", "push"}) c.exec(c.home, std::string("/plugin enable ") + p);
        auto sent = [&] { return clock += 60000, all(c.take(s)); };
        auto last = [&](Buffer* x) { return x->lines.back().text; };
        sent();
        // pmguard: /query lets them through, a stranger is held, then allowed with what they said
        c.exec(s->status, "/query zed"), c.exec(s->status, "/query al");
        assert(has(c.opt("server.ex", "pm_allowed"), "zed") && has(c.opt("server.ex", "pm_allowed"), "al") && c.find(s, "al"));
        feed(":stranger!u@h PRIVMSG me_ :hi there\r\n"), assert(!c.find(s, "stranger") && has(last(s->status), "Held a private message from stranger"));
        assert(has(sent(), "NOTICE stranger :I don't take private messages"));
        feed(":stranger!u@h PRIVMSG me_ :\x01" "ACTION waves\x01\r\n:NickServ!s@s NOTICE me_ :services\r\n:Serv!s@s PRIVMSG me_ :svc\r\n");
        assert(!has(sent(), "NOTICE stranger") && c.find(s, "Serv"));
        c.exec(s->status, "/pmguard"), assert(has(last(s->status), "stranger: 2 held, the first ") && has(last(s->status), "<stranger> hi there"));
        c.exec(s->status, "/pmguard show stranger"), assert(has(last(s->status), "* stranger waves"));
        c.exec(s->status, "/pmguard allow stranger");
        assert(c.find(s, "stranger") && c.find(s, "stranger")->lines.size() >= 2 && has(c.find(s, "stranger")->lines[0].text, "<stranger> hi there") && has(c.opt("server.ex", "pm_allowed"), "stranger"));
        feed(":stranger!u@h NICK stranger2\r\n"), assert(has(c.opt("server.ex", "pm_allowed"), "stranger2"));
        c.exec(s->status, "/pmguard deny stranger2"), assert(!has(c.opt("server.ex", "pm_allowed"), "stranger2"));
        c.exec(s->status, "/msg other hello"), assert(has(sent(), "PRIVMSG other :hello") && has(c.opt("server.ex", "pm_allowed"), "other"));
        c.exec(s->status, "/pmguard allowed"), assert(has(last(s->status), "Let through on ex: ") && has(c.nick_menu(b, "bob").at(c.nick_menu(b, "bob").size() - 1).second + c.nick_menu(b, "bob").at(c.nick_menu(b, "bob").size() - 3).second, "/pmguard allow bob"));
        // autosort: a network's tabs together, A to Z; a /moved one stays
        c.plug_tick();
        { std::vector<std::string> v; for (auto& x : c.bufs) if (x->srv == s && x.get() != s->status) v.push_back(irc_lower(x->name)); assert(c.bufs[1].get() == s->status && std::is_sorted(v.begin(), v.end())); }
        c.exec(c.find(s, "zed"), "/move 1"), c.plug_tick(), assert(c.bufs[2]->name == "zed" && c.bufs[2]->placed);  // first among its network's tabs: right after its server tab
        {   // /move N counts a network's own tabs (the webchat's drag sends that): never above its server tab, never past the network, 9999 is the end
            Buffer* z = c.find(s, "zed");
            size_t last = 0;
            for (size_t i = 0; i < c.bufs.size(); i++) if (c.bufs[i]->srv == s) last = i;
            c.exec(z, "/move 9999"), assert(c.bufs[0].get() == c.home && c.bufs[1].get() == s->status && c.bufs[last].get() == z);
            c.exec(z, "/move 2"), assert(c.bufs[1].get() == s->status && c.bufs[3].get() == z);
            c.exec(c.home, "/move 1"), assert(c.home->lines.back().kind == LK::ERROR && has(c.home->lines.back().text, "Usage: /move N") && c.bufs[0].get() == c.home);
        }
        // awaylog and push: while the server has you away
        std::vector<std::string> urls;
        c.get_file = [&](const std::string& u, size_t, std::function<void(bool, const std::string&)> done) { urls.push_back(u), done(true, "{}"); };
        c.exec(c.home, "/set push.topic mytopic");
        feed(":bob!u@h PRIVMSG #auto :hey me_ here\r\n"), assert(urls.empty());  // you're here and attached
        s->away = true, c.plug_tick();
        feed(":bob!u@h PRIVMSG #auto :hey me_ again\r\n:al!u@h PRIVMSG me_ :psst\r\n");
        assert(urls.size() == 2 && has(urls[0], "https://ntfy.sh/mytopic/publish?title=bob%20in%20%23auto%20%28ex%29&message=hey%20me_%20again") && has(urls[1], "title=al%20%28ex%29&message=psst"));
        s->away = false, c.plug_tick();
        { bool head = false, line = false; for (auto& l : s->status->lines) head |= has(l.text, "While you were away (") && has(l.text, "1 mention in #auto, 1 PM from al"), line |= has(l.text, "<bob> hey me_ again"); assert(head && line); }
        assert(has(last(c.active), "2 messages for you while you were away"));
        c.exec(b, "/awaylog"), assert(has(last(b), "<al> psst") && has(b->lines[b->lines.size() - 2].text, "#auto <bob> hey me_ again") && has(b->lines[b->lines.size() - 3].text, "While you were away"));
        c.exec(b, "/awaylog clear"), c.exec(b, "/awaylog"), assert(has(last(b), "nothing came"));
        c.exec(b, "/push test"), assert(urls.size() == 3 && has(urls[2], "title=iSekur&message=push%20works"));
        c.get_file = [&](const std::string&, size_t, std::function<void(bool, const std::string&)> done) { done(false, ""); };
        c.exec(b, "/push test"), assert(has(b->lines[b->lines.size() - 2].text, "push failed"));  // the test line came first in real life: the answer is later
        c.get_file = nullptr;
        // keep_nick: ISON every 30 s while our nick is taken, the grab (refusals not shown), /ghost, ours again
        sent(), s->monitor = false, s->keep = "me", s->nick = "me_", s->keep_try = s->keep_at = 0, s->keep_up = s->keep_offered = false, s->account.clear();
        clock += 31000, c.chan_timers(), assert(has(all(c.take(s)), "ISON :me"));
        feed(":x 303 me_ :me\r\n"), assert(!has(sent(), "NICK me\r\n"));  // still held, and nobody to suggest /ghost to
        feed(":x 900 me_ me_!u@h acct :You are now logged in as acct\r\n"), assert(s->account == "acct" && has(s->status->lines[s->status->lines.size() - 2].text + last(s->status) + last(c.active), "/ghost"));
        c.exec(b, "/ghost"), assert(has(sent(), "PRIVMSG NickServ :GHOST me\r\n") && has(last(b), "Asked NickServ to disconnect me"));
        feed(":me!u@h QUIT :ghosted\r\n"), assert(has(all(c.take(s)), "NICK me\r\n"));  // the holder left (take, not sent: the clock stays for the 433)
        { size_t n = s->status->lines.size(); feed(":x 433 me_ me :in use\r\n"), assert(s->status->lines.size() == n && !s->keep_try); }
        clock += 61000, feed(":x 303 me_ :\r\n"), assert(has(sent(), "NICK me\r\n"));
        feed(":me_!u@h NICK me\r\n"), assert(s->keep.empty() && s->nick == "me");
        c.exec(b, "/ghost"), assert(has(last(b), "Nothing to take back"));
        s->keep = "me", c.exec(b, "/nick zork"), assert(s->keep.empty() && has(sent(), "NICK zork\r\n"));  // your own choice stops it
        c.exec(b, "/nick me_"), feed(":me!u@h NICK me_\r\n"), sent();
        // with MONITOR: taken at 731, left alone at 730
        s->monitor = true, s->keep = "me", s->keep_try = s->keep_at = 0, sent();
        feed(":x 730 me_ :me!u@h\r\n"), assert(s->keep_up && !has(sent(), "NICK me\r\n"));
        feed(":x 731 me_ :me\r\n"), assert(!s->keep_up && has(sent(), "NICK me\r\n"));
        s->keep.clear(), s->keep_try = s->keep_at = 0, s->monitor = false;
        // our own password to services, echoed back, isn't shown
        feed(":me_!u@h PRIVMSG NickServ :IDENTIFY hunter2\r\n"), assert(c.find(s, "NickServ") && has(last(c.find(s, "NickServ")), "IDENTIFY \u2026") && !has(last(c.find(s, "NickServ")), "hunter2"));
        c.close(c.find(s, "NickServ"));
        // Up's lines: per tab, shared with the webchat, no passwords
        {
            std::string id = std::to_string(b->id);
            b->sent.clear();
            for (const char* l : {"hello", "hello", "/msg NickServ identify hunter2", "/msg NickServ GHOST me hunter2", "one\n/login x y", "two\nthree"}) c.keep_sent(b, l);
            assert(b->sent.size() == 2 && b->sent[0] == "hello" && b->sent[1] == "two\nthree");
            std::vector<std::string> told;
            auto was = c.cast;
            c.cast = [&](const std::string& j) { told.push_back(j); };
            c.web_input("{\"t\":\"sent\",\"buf\":" + id + ",\"text\":\"from a page\",\"from\":\"p1\"}");
            c.web_input("{\"t\":\"sent\",\"buf\":" + id + ",\"text\":\"/login a b\",\"from\":\"p1\"}");
            c.cast = was;
            assert(b->sent.back() == "from a page" && told.size() == 1 && has(told[0], "\"x\":\"from a page\",\"from\":\"p1\""));
            assert(has(all(c.web_snapshot()), "{\"t\":\"hist\",\"tabs\":{") && has(all(c.web_snapshot()), "\"" + id + "\":[\"hello\",\"two\\u000athree\",\"from a page\"]"));
        }
        // /set autojoin_sync on: what is open goes in
        c.cfg["server.ex"].erase("autojoin_sync"), c.exec(b, "/set general.autojoin_sync off"), c.cfg["server.ex"]["autojoin"] = "#elsewhere";
        c.exec(b, "/set general.autojoin_sync on"), assert(has(c.opt("server.ex", "autojoin"), "#elsewhere") && has(c.opt("server.ex", "autojoin"), "#auto"));
        sent();
        // seen
        feed(":kim!u@h JOIN #auto\r\n"), c.exec(b, "/seen kim"), assert(has(last(b), "kim is here now, in #auto"));
        feed(":kim!u@h PART #auto :bye\r\n"), c.exec(b, "/seen kim"), assert(has(last(b), "kim was last seen ") && has(last(b), "leaving #auto (bye)"));
        c.exec(b, "/seen nobody"), assert(last(b) == "I haven't seen nobody");
        c.exec(c.home, "/set seen.reply on"), sent();
        feed(":zed!u@h PRIVMSG #auto :!seen kim\r\n"), assert(has(all(c.take(s)), "PRIVMSG #auto :kim was last seen "));
        feed(":zed!u@h PRIVMSG #auto :!seen kim\r\n"), assert(!has(all(c.take(s)), "PRIVMSG #auto"));  // once every 10 s
        clock += 11000, feed(":zed!u@h PRIVMSG #auto :!seen kim\r\n"), assert(has(all(c.take(s)), "PRIVMSG #auto :kim was last seen "));
        c.exec(b, "/seen zed"), assert(has(last(b), "zed was last seen ") && has(last(b), "saying: !seen kim in #auto"));
        // remind
        c.exec(b, "/remind 1h30m call home"), assert(has(last(b), "I'll remind you in 1h30m") && c.cfg["store.remind"]["next"] == "2");
        c.exec(b, "/remind"), assert(has(last(b), "1. in 1h29m") || has(last(b), "1. in 1h30m"));
        c.exec(b, "/remind 25:00 x"), assert(b->lines.back().kind == LK::ERROR);
        c.exec(b, "/remind soon x"), assert(b->lines.back().kind == LK::ERROR);
        c.exec(b, "/remind 18:30 tea"), assert(has(last(b), "I'll remind you in "));
        c.exec(b, "/remind del 2"), assert(has(last(b), "Removed: ") && c.cfg["store.remind"].size() == 2);
        c.cfg["store.remind"]["r9"] = std::to_string((long long)time(nullptr) - 5) + "\tex\t#auto\tcheck the oven", c.plug_tick();
        assert(last(b) == "Reminder: check the oven" && !c.cfg["store.remind"].count("r9"));
        c.exec(b, "/remind del 1"), assert(c.cfg["store.remind"].size() == 1);
        // pasteguard: several lines become a link; a failed upload sends nothing
        std::vector<std::string> posted;
        int answer = 201;
        c.http_post = [&](const std::string&, const std::string& text, std::function<void(int, const std::string&)> done) { posted.push_back(text), done(answer, answer == 201 ? "https://paste.rs/abc\n" : ""); };
        sent();
        c.exec(b, "one\ntwo\nthree"), assert(posted.size() == 1 && posted[0] == "one\ntwo\nthree\n" && has(sent(), "PRIVMSG #auto :https://paste.rs/abc (3 lines)"));
        c.exec(b, "one\ntwo"), assert(posted.size() == 1 && has(sent(), "PRIVMSG #auto :one\r\nPRIVMSG #auto :two\r\n"));
        c.exec(b, "/me x\ny\nz\nw"), assert(posted.size() == 1);  // a command in it: not a paste of chat
        answer = 500, sent();
        c.exec(b, "a\nb\nc"), assert(!has(sent(), "PRIVMSG") && has(last(b), "The paste didn't upload (HTTP 500), nothing was sent"));
        answer = 201, c.exec(b, "/pasteguard retry"), assert(has(sent(), "https://paste.rs/abc (3 lines)"));
        answer = 500, c.exec(b, "a\nb\nc"), sent(), c.exec(b, "/pasteguard send"), assert(has(sent(), "PRIVMSG #auto :a\r\nPRIVMSG #auto :b\r\nPRIVMSG #auto :c\r\n"));
        c.exec(b, "/pasteguard send"), assert(b->lines.back().kind == LK::ERROR);
        assert(c.plug_paste_on(b) && has(c.web_buf(b, true), "\"pc\":0"));
        c.http_post = nullptr;
        // a disabled plugin has no command; the panel and the window list them
        c.exec(c.home, "/plugin disable seen"), c.exec(b, "/seen kim"), assert(b->lines.back().kind == LK::ERROR && has(last(b), "/plugin enable seen"));
        std::string pj = c.plugins_json(nullptr);
        for (const char* p : {"autosort", "awaylog", "seen", "remind", "pmguard", "pasteguard", "push"}) assert(has(pj, std::string("\"name\":\"") + p + "\""));
        assert(has(pj, "\"key\":\"topic\"") && has(pj, "\"cmds\":[\"remind\"]"));
        for (const char* p : {"autosort", "awaylog", "seen", "remind", "pmguard", "pasteguard", "push"}) c.exec(c.home, std::string("/plugin disable ") + p);
        c.cfg["server.ex"].erase("pm_allowed"), c.cfg.erase("store.remind");
        for (auto& x : std::vector<std::string>{"zed", "al", "other", "stranger", "Serv"}) if (Buffer* q = c.find(s, x)) c.close(q);
        s->nick = "me_", sent();
    }

    // labeled-response, draft/multiline, draft/event-playback
    {
        auto sent = [&] { return clock += 60000, all(c.take(s)); };
        sent();
        for (const char* k : {"labeled-response", "draft/multiline"}) s->caps.insert(k);
        s->cap_vals["draft/multiline"] = "max-bytes=4096,max-lines=10";
        c.exec(b, "/whois bob"), assert(has(sent(), "@label=i1 WHOIS ") && s->labels["i1"] == b->id);
        s->typed_in = c.home->id, s->typed_at = 0;
        long long hn = c.home->added, bn = b->added;
        c.select(c.home);  // the answer, a batch as servers send it: one block, in the tab it was asked from
        feed("@label=i1 :x BATCH +w1 labeled-response\r\n@batch=w1 :x 311 me_ bob u h * :Real Name\r\n@batch=w1 :x 318 me_ bob :End\r\n:x BATCH -w1\r\n");
        assert(b->added == bn + 1 && b->lines.back().badge_kind == 'w' && c.home->added == hn && !s->labels.count("i1"));
        c.select(b);
        size_t sn = s->status->lines.size();
        feed("@label=i9 :x ACK\r\n"), assert(s->status->lines.size() == sn);
        c.exec(b, "hello"), assert(!has(sent(), "@label"));  // only a typed command is labeled
        // sending a paste as one message; too many lines go one by one
        c.exec(b, "a\nb\nc");
        std::string o = sent();
        assert(has(o, " draft/multiline #auto\r\n@batch=m") && has(o, " PRIVMSG #auto :b\r\n") && has(o, "BATCH -m") && b->lines[b->lines.size() - 3].text == "a" && b->lines.back().text == "c");
        c.exec(b, std::string(800, 'x') + "\nsecond"), o = sent(), assert(has(o, ";draft/multiline-concat PRIVMSG #auto :xxx")), sent();
        c.exec(b, "1\n2\n3\n4\n5\n6\n7\n8\n9\n10\n11"), o = sent(), assert(!has(o, "BATCH") && has(o, "PRIVMSG #auto :1\r\n")), sent(), sent(), sent();  // the flood limit lets five out at a time
        c.exec(b, "/me x\ny"), o = sent(), assert(!has(o, "BATCH"));
        // receiving one: each line shown, the concat part joined
        feed("@time=2020-01-01T00:00:00.000Z;msgid=abc :bob!u@h BATCH +x1 draft/multiline #auto\r\n@batch=x1 :bob!u@h PRIVMSG #auto :first\r\n@batch=x1;draft/multiline-concat :bob!u@h PRIVMSG #auto : more\r\n@batch=x1 :bob!u@h PRIVMSG #auto :second\r\n:bob!u@h BATCH -x1\r\n");
        assert(b->lines[b->lines.size() - 2].text == "first more" && b->lines.back().text == "second" && b->lines[b->lines.size() - 2].msgid == "abc" && b->lines.back().msgid.empty() && s->multi.empty());
        // event-playback: the replay's joins and quits are lines, the nick list stays as it is
        feed(":bob!u@h JOIN #auto\r\n"), assert(b->nicks.count("bob") && !b->nicks.count("newbie"));
        feed(":x BATCH +h1 chathistory #auto\r\n@batch=h1;time=2020-01-01T00:00:01.000Z :newbie!n@host JOIN #auto\r\n@batch=h1;time=2020-01-01T00:00:02.000Z :bob!u@h QUIT :gone\r\n:x BATCH -h1\r\n");
        assert(b->nicks.count("bob") && !b->nicks.count("newbie"));
        bool j = false, q = false;
        for (auto& l : b->lines) j |= l.kind == LK::JOIN && l.text == "newbie (n@host) has joined #auto" && l.ts == 1577836801, q |= l.kind == LK::QUIT && l.text == "bob (u@h) has quit (gone)";
        assert(j && q);
        for (const char* k : {"labeled-response", "draft/multiline"}) s->caps.erase(k);
        s->labels.clear(), sent();
    }

    // a drop: back with the same channels; gone for good when removed
    c.disconnected(s, "test");
    assert(!b->joined && b->want && s->retry_at > clock);
    c.connected(s), feed(":x 001 me :hi\r\n");
    assert(has(all(c.take(s)), "JOIN #auto key\r\n"));
    // a refused MARKREAD (no account) stops them until a login
    {
        s->caps.insert("draft/read-marker");
        c.take(s), clock += 60000;
        feed(":x FAIL MARKREAD ACCOUNT_REQUIRED #auto :You must be logged in\r\n"), assert(s->markread_off);
        b->read_sent = 0, c.select(c.home), c.select(b), assert(!has(all(c.take(s)), "MARKREAD"));
        feed(":x 900 me me!u@h acct :You are now logged in as acct\r\n"), assert(!s->markread_off);
        s->caps.erase("draft/read-marker");
    }
    // cap off, join_wait (+x and a perform: the channels wait for the hidden host), a legacy charset
    {
        auto out = [&] { return clock += 60000, all(c.take(s)); };
        c.exec(c.home, "/set server.ex.cap off"), c.connected(s), assert(!has(out(), "CAP LS"));
        c.exec(c.home, "/set server.ex.cap on"), c.exec(c.home, "/set server.ex.umodes +x"), c.exec(c.home, "/set server.ex.perform /msg X login a b");
        c.connected(s), out(), feed(":x 001 me_ :Welcome\r\n");
        std::string o = out();
        assert(has(o, "PRIVMSG X :login a b") && !has(o, "JOIN #auto") && s->join_hold);
        feed(":x 396 me_ h.example :is now your host\r\n"), o = out(), assert(has(o, "JOIN #auto") && !s->join_hold);
        c.connected(s), out(), feed(":x 001 me_ :Welcome\r\n"), out(), c.exec(c.home, "/set server.ex.join_wait off"), c.connected(s), out(), feed(":x 001 me_ :Welcome\r\n");
        assert(has(out(), "JOIN #auto"));
        c.exec(c.home, "/set server.ex.perform /msg X hi $nick $nick"), c.connected(s), out(), feed(":x 001 $nick :Welcome\r\n");  // a server that calls us "$nick": no hang
        assert(has(out(), "PRIVMSG X :hi $nick $nick"));
        c.connected(s), out(), feed(":x 001 me_ :Welcome\r\n"), assert(has(out(), "PRIVMSG X :hi me_ me_"));
        c.cfg["server.ex"].erase("umodes"), c.cfg["server.ex"].erase("perform"), c.exec(c.home, "/set server.ex.join_wait on");
        c.exec(c.home, "/set server.ex.encoding iso-8859-9"), c.exec(c.home, "/set server.ex.encoding klingon"), assert(c.opt("server.ex", "encoding") == "iso-8859-9");
        feed(":bob!u@h PRIVMSG #auto :k\xfdz\r\n"), assert(b->lines.back().text == "k\xc4\xb1z");
        c.exec(c.open(s, BT::QUERY, "carol"), "k\xc4\xb1z \xe2\x82\xac"), o = out() + out() + out() + out();
        if (!has(o, "PRIVMSG carol :k\xfdz ?\r\n")) fprintf(stderr, "[%s]\n", o.c_str());
        assert(has(o, "PRIVMSG carol :k\xfdz ?\r\n"));
        c.exec(c.home, "/set server.ex.encoding utf-8");
        c.cfg["server.ex"].erase("encoding"), assert(c.opt("server.ex", "encoding").empty());
    }
    // STS: plain text is told to move to TLS; over checked TLS the policy is kept for its duration
    {
        c.exec(c.home, "/server plain.example.org 6667 -name pl -noconnect");
        Server* p = c.by_name("pl");
        auto pf = [&](const std::string& t) { c.feed(p, t.data(), t.size()); };
        c.clock_ok = true, c.connected(p), c.take(p);
        unsigned g = p->gen;
        pf(":x CAP * LS :sasl sts=port=6697,duration=1000\r\n");
        int port = 0;
        assert(p->sts_port == 6697 && p->gen != g && c.sts_target(p, port) && port == 6697);
        p->conn_tls = true, p->sts_port = 0, c.connected(p), p->conn_tls = true, c.take(p);
        pf(":x CAP * LS :sts=port=6697,duration=1000\r\n");
        assert(c.cfg["store.sts"].count("plain.example.org") && c.sts_target(p, port) && port == 6697);
        p->conn_tls = true, c.connected(p), p->conn_tls = true, pf(":x CAP * LS :sts=duration=0\r\n");
        assert(!c.sts_target(p, port) && c.cfg["store.sts"].empty());
        c.exec(c.home, "/server del pl");
    }
    // a tab opened again starts with the tail of its log
    {
        std::string d = "/tmp/claude-501/lgt";
        if (system(("rm -rf " + d + " && mkdir -p " + d + "/ex").c_str())) abort();
        FILE* f = fopen((d + "/ex/#lgx.2026-12-15.log").c_str(), "w");
        fputs("2026-12-15 10:00:00 <bob> hello\n2026-12-15 10:00:05 -!- bob has joined #lgx\n", f), fclose(f);
        c.log_dir = d, c.exec(c.home, "/set general.log on");
        Buffer* h = c.open(s, BT::CHANNEL, "#lgx");
        assert(h->lines.size() == 3 && h->lines[0].text == "hello" && h->lines[2].text == "--- end of log history ---");
        c.exec(c.home, "/set general.log off"), c.log_dir.clear();
    }
    // znc.in/playback and no-implicit-names
    {
        auto sent = [&] { return clock += 60000, all(c.take(s)); };
        c.disconnected(s, "t"), c.connected(s), sent();
        feed(":x CAP * LS :znc.in/playback znc.in/server-time-iso znc.in/batch no-implicit-names multi-prefix\r\n");
        assert(has(sent(), "CAP REQ :multi-prefix znc.in/batch znc.in/playback znc.in/server-time-iso\r\n"));  // the empty names ask only when the network's no_implicit_names is on
        c.exec(c.home, "/set server.ex.no_implicit_names on"), c.disconnected(s, "t"), c.connected(s), sent();
        feed(":x CAP * LS :znc.in/playback no-implicit-names draft/no-implicit-names\r\n"), assert(has(sent(), "CAP REQ :draft/no-implicit-names no-implicit-names znc.in/playback\r\n"));
        feed(":x CAP * ACK :no-implicit-names znc.in/playback\r\n:x 001 me :hi\r\n");
        assert(s->names_off() && has(sent(), "PRIVMSG *playback :PLAY * "));
        // a join brings no list: only us, until the tab is on screen
        c.select(b);
        feed(":me!u@h JOIN #auto\r\n"), assert(b->joined && b->nicks.size() == 1 && b->nicks.count("me") && !b->names_got);
        feed(":bob!u@h JOIN #auto\r\n"), assert(b->nicks.size() == 2);
        clock += 2000, c.tick(), assert(b->names_got && has(sent(), "NAMES #auto\r\n"));
        feed(":x 353 me = #auto :@op me bob\r\n:x 366 me #auto :End\r\n"), assert(b->nicks.size() == 3 && b->nicks["op"].prefix == "@");
        sent();
        c.exec(b, "/names"), assert(!has(sent(), "NAMES"));  // the list is in: shown from here
        feed(":me!u@h JOIN #auto\r\n"), assert(!b->names_got), c.exec(b, "/names"), assert(has(sent(), "NAMES #auto\r\n") && b->names_show);
        feed(":x 353 me = #auto :me bob\r\n:x 366 me #auto :End\r\n"), assert(!b->names_show && b->names_got && b->lines.back().text.find("bob") != std::string::npos);
        // what ZNC plays back is a batch of history: merged by time, nothing doubled
        long long n0 = b->added;
        feed(":x BATCH +z1 znc.in/playback #auto\r\n@batch=z1;time=2020-01-01T00:00:05.000Z :zed!u@h PRIVMSG #auto :old text\r\n@batch=z1;time=2020-01-01T00:00:05.000Z :zed!u@h PRIVMSG #auto :old text\r\n:x BATCH -z1\r\n");
        int old = 0;
        for (auto& l : b->lines) old += l.text == "old text" && l.ts == 1577836805;
        assert(old == 1 && b->added == n0 + 1 && s->hist.empty());
        c.exec(c.home, "/set server.ex.no_implicit_names off"), s->caps.erase("no-implicit-names"), s->caps.erase("draft/no-implicit-names"), s->caps.erase("znc.in/playback");
        c.disconnected(s, "t"), c.connected(s), feed(":x 001 me :hi\r\n"), sent();
    }
    {  // autoaway: closing a tab parts, and still isn't you sending something
        feed(":" + s->nick + "!u@h JOIN #tmp\r\n");
        Buffer* tmp = c.find(s, "#tmp"); assert(tmp);
        auto was = s->wrote;
        c.spoke = false, c.user_exec(tmp, "/close");
        assert(!c.find(s, "#tmp") && s->wrote == was + 1 && !c.spoke);
    }
    c.exec(c.home, "/server rename ex two");
    assert(c.opt("server.two", "host") == "irc.example.org" && !c.cfg.count("server.ex"));
    c.exec(b, "/server del two");
    assert(c.servers.empty() && c.bufs.size() == 1 && c.active == c.home && !c.cfg.count("server.two"));
    assert(ini_parse(ini_write(c.cfg), false) == c.cfg);
    puts("ok");
}
