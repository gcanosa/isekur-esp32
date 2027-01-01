// The smaller commands of the full iSekur: ignores, hilight words, notify, aliases, /grep, tab tools and the
// channel op tools. Nothing here runs until it's used, but chan_timers() once a second.
#include "irc.h"
#include <algorithm>
#include <cstring>

// * and ? (irc_lower case): "bob*", "*!*@host"
bool glob(const std::string& p, const std::string& s) {
    size_t i = 0, j = 0, star = std::string::npos, mark = 0;
    while (j < s.size()) {
        if (i < p.size() && (p[i] == '?' || p[i] == s[j])) i++, j++;
        else if (i < p.size() && p[i] == '*') star = i++, mark = j;
        else if (star != std::string::npos) i = star + 1, j = ++mark;
        else return false;
    }
    while (i < p.size() && p[i] == '*') i++;
    return i == p.size();
}
static std::string mask_of(const std::string& w) { return w.find_first_of("!@*?") == std::string::npos ? w + "!*@*" : w; }
static bool has_word(const std::string& list, const std::string& w) {
    for (auto& x : split(list, ' ')) if (!x.empty() && irc_lower(x) == irc_lower(w)) return true;
    return false;
}
// "/cmd && /cmd" as shown: /msg Bot IDENTIFY secret's password stays out of sight
std::string perform_show(const std::string& v) {
    static const std::set<std::string> V = {"identify", "id", "login", "auth", "ident", "register"};
    std::string o;
    for (size_t at = 0;;) {
        size_t e = v.find("&&", at);
        auto w = split(trim(v.substr(at, e == std::string::npos ? e : e - at)), ' ');
        if (w.size() >= 4 && irc_lower(w[0]) == "/msg" && V.count(irc_lower(w[2])) && w.back()[0] != '$') w.back() = "********";
        std::string c;
        for (auto& x : w) c += (c.empty() ? "" : " ") + x;
        o += (o.empty() ? "" : " && ") + c;
        if (e == std::string::npos) return o;
        at = e + 2;
    }
}

// the names iSekur knows for a command's next word (its ARG_NAMES in web/index.html); before: the words already there
std::vector<std::pair<std::string, std::string>> Core::arg_names(const Buffer* b, const std::string& cmd, const std::vector<std::string>& before) const {
    std::vector<std::pair<std::string, std::string>> out;
    size_t n = before.size();
    std::string w = n ? irc_lower(before[0]) : "";
    auto is = [&](std::initializer_list<const char*> l) { return n == 1 && std::any_of(l.begin(), l.end(), [&](const char* x) { return w == x; }); };
    auto mine = [&](const char* key) {
        std::vector<std::string> v;
        if (b && b->srv) for (auto& x : split(opt("server." + b->srv->name, key), ' ')) if (!x.empty()) v.push_back(x);
        return v;
    };
    if ((cmd == "connect" && !n) || (cmd == "server" && is({"del", "rename"}))) {
        for (auto& s : servers) out.push_back({s->name, opt("server." + s->name, "host") + (s->state == SS::CONNECTED ? "  (connected)" : "")});
    } else if (cmd == "alias" && (!n || is({"del"}))) {
        if (auto al = cfg.find("alias"); al != cfg.end()) for (auto& [k, v] : al->second) if (!v.empty()) out.push_back({k, perform_show(v)});
    } else if (cmd == "win" && !n) {
        for (auto& t : bufs) if (int i = tab_num(t.get()); i >= 0) out.push_back({std::to_string(i), t->name + (t->srv && t->type != BT::STATUS ? "  " + t->srv->name : "")});
    } else if (cmd == "theme" && is({"update"})) for (auto& t : theme_names()) out.push_back({t, ""});
    else if (cmd == "perform" && is({"preset"})) out = {{"undernet", "X"}, {"quakenet", "Q"}, {"eggdrop", "a bot"}, {"idlerpg", "the IdleRPG bot"}};
    else if (cmd == "hilight" && is({"del"})) for (auto& h : mine("hilight_words")) out.push_back({h, ""});
    else if (cmd == "notify" && is({"del"})) for (auto& h : mine("notify")) out.push_back({h, ""});
    else if (cmd == "unignore" && !n) {
        for (auto& h : mine("ignore")) out.push_back({ign_mask(h), ""});
        if (b && b->srv) for (auto& h : b->srv->blocked) out.push_back({h, "kept by the bouncer"});
    }
    else if (cmd == "keys" && is({"set", "add", "default"})) {
        for (auto& r : key_rows(keymap())) if (!r.act.empty()) {
            std::string l;
            for (auto& k : split(r.specs, ' ')) if (!k.empty()) l += (l.empty() ? "" : ", ") + key_label(k);
            out.push_back({r.act, l});
        }
    } else if (cmd == "plugin" && is({"enable", "disable", "set"})) {
        for (auto& p : PLUGINS) if (bool o = on(p.name, "enabled"); w == "set" || o == (w == "disable")) out.push_back({p.name, o ? "on" : "off"});
    } else if (cmd == "plugin" && n == 2 && w == "set")
        for (auto& k : KEYS) if (irc_lower(before[1]) == k.sec) out.push_back({k.key, key_show(k, opt(k.sec, k.key))});
    return out;
}

static std::string edit_words(const std::string& list, const std::string& w, bool add) {  // a space separated list, without w or with it once
    std::string o;
    for (auto& x : split(list, ' ')) if (!x.empty() && irc_lower(x) != irc_lower(w)) o += (o.empty() ? "" : " ") + x;
    return add ? o + (o.empty() ? "" : " ") + w : o;
}

std::string Core::ignore_types(Server* s, const std::string& prefix) {
    if (prefix.find('!') == std::string::npos) return "";  // servers and services' notices stay
    std::string who = irc_lower(prefix), out = s->blocked.count(who.substr(0, who.find('!'))) ? "pcntid" : "", types;
    time_t now = time(nullptr), until;
    for (const std::string& sec : {std::string("server.") + s->name, std::string("general")})  // general: /ignore -w, every network
        for (auto& e : split(opt(sec, "ignore"), ' ')) {
            std::string mask = ign_mask(e, &until, &types);
            if ((!until || until > now) && !mask.empty() && glob(irc_lower(mask), who)) {
                if (types.find('x') != std::string::npos) return "";  // an exception wins over any ignore
                out += types;
            }
        }
    return out;
}
bool Core::ignored(Server* s, const std::string& prefix) { return ignore_types(s, prefix).find_first_of("pcntidj") != std::string::npos; }
bool Core::hilight_word(Server* s, const std::string& text) {  // hilight_words: whole words, * inside
    std::string ws = opt("server." + s->name, "hilight_words");
    if (ws.empty()) return false;
    std::vector<std::string> words;
    std::string t = irc_lower(text), cur;
    for (char c : t + " ") {
        if (isalnum((unsigned char)c) || strchr("_-[]{}|^*", c) || (unsigned char)c >= 0x80) cur += c;
        else if (!cur.empty()) words.push_back(cur), cur.clear();
    }
    for (auto& h : split(ws, ' '))
        for (auto& w : words) if (!h.empty() && glob(irc_lower(h), w)) return true;
    return false;
}

void Core::chan_timers() {  // once a second
    time_t t = time(nullptr);
    long long now = now_ms();
    for (auto& s : servers)
        for (auto& [ch, at] : s->av_sync) if (at && t >= at) at = 0, send(s.get(), "METADATA " + ch + " SYNC");
    for (auto& b : bufs)
        for (auto it = b->typing.begin(); it != b->typing.end();)
            if (it->second <= now) it = b->typing.erase(it), changed(b.get());
            else ++it;
    if (attached()) mark_read(active);
    for (auto& sp : servers)  // no end to a ban list: an error shown elsewhere, or a server that doesn't say
        if (sp->bl.loading && t - sp->bl.at > 15) {
            sp->bl.loading = false, sp->bl.err = "The server did not send the list";
            if (Buffer* b = find(sp.get(), sp->bl.chan); b && cast) cast(web_bans(b));
        }
    for (size_t i = 0; i < tempbans.size();) {
        auto& x = tempbans[i];
        Server* s = by_name(x.net);
        if (t < x.at) { i++; continue; }
        if (s && s->state == SS::CONNECTED) send(s, "MODE " + x.chan + " -b " + x.mask);
        tempbans.erase(tempbans.begin() + i);  // a network that is gone keeps it (ponytail: not saved either)
    }
    for (auto& r : rotates)
        if (now >= r.next) {
            if (Server* s = by_name(r.net); s && s->state == SS::CONNECTED) send(s, "TOPIC " + r.chan + " :" + r.topics[r.i++ % r.topics.size()]);
            r.next = now + r.every * 60000LL;
        }
    for (auto& sp : servers) {  // notify: MONITOR where the server has it, ISON once a minute where not
        Server* s = sp.get();
        std::string l = opt("server." + s->name, "notify");
        if (!s->keep.empty() && son(s, "keep_nick")) l = l.empty() ? s->keep : s->keep + " " + l;  // first: a short MONITOR list cuts the end
        if (s->state != SS::CONNECTED) { s->notify_sent = s->monitor = false, s->online.clear(); continue; }
        if (l.empty() || now - s->up_at < 5000) continue;
        if (s->monitor && !s->notify_sent) {
            std::string c;
            for (auto& n : split(l, ' ')) if (!n.empty()) c += (c.empty() ? "" : ",") + n;
            send(s, "MONITOR + " + c), s->notify_sent = true;
        } else if (!s->monitor && now - s->ison_at >= (s->keep.empty() ? 60000 : 30000)) s->ison_at = now, send(s, "ISON :" + l);
        if (s->keep_at && now >= s->keep_at) {  // the last try for our nick was refused, and nobody has it
            s->keep_at = 0;
            if (!s->keep_up) keep_grab(s);
        }
    }
}
// keep_nick: ours was in use when we connected (our old connection, mostly). Watched with /notify's nicks, taken when it goes
bool Core::keep_refused(const Server* s, const Msg& m) const {
    return s->keep_try && now_ms() - s->keep_try < 30000 && (m.cmd == "433" || m.cmd == "437" || m.cmd == "438" || m.cmd == "447") &&
           (m.p(1).empty() || s->chantypes.find(m.p(1)[0]) == std::string::npos);
}
void Core::keep_grab(Server* s) {
    long long now = now_ms();
    if (s->keep.empty() || s->state != SS::CONNECTED || (s->keep_try && now - s->keep_try < 5000) || !son(s, "keep_nick")) return;
    s->keep_try = now, s->keep_at = now + 60000;
    unsigned long w = s->wrote;
    send(s, "NICK " + s->keep);
    s->wrote = w;  // not something you did
}
void Core::keep_offer(Server* s) {
    if (s->keep.empty() || !s->keep_up || s->keep_offered || !son(s, "keep_nick") || (s->account.empty() && opt("server." + s->name, "nickserv_pass").empty())) return;
    s->keep_offered = true;
    info_note(on_screen(s),
              s->keep + " is still in use, maybe by your old connection. /ghost asks NickServ to disconnect it; otherwise you get " + s->keep + " back once it's free");
}
void Core::keep_stop(Server* s) {
    std::string n = s->keep;
    s->keep.clear(), s->keep_try = s->keep_at = 0;
    if (!n.empty() && s->monitor && s->state == SS::CONNECTED && !has_word(opt("server." + s->name, "notify"), n)) send(s, "MONITOR - " + n);
}

void Core::notify_seen(Server* s, const std::string& nicks, bool on, bool all) {  // all: ISON's answer, those not in it are gone
    std::set<std::string> now;
    for (auto& w : split(nicks, all ? ' ' : ',')) if (!w.empty()) now.insert(w.substr(0, w.find('!')));
    if (!s->keep.empty()) {
        bool in = std::any_of(now.begin(), now.end(), [&](auto& n) { return irc_lower(n) == irc_lower(s->keep); });
        if (all || in) {
            s->keep_up = all ? in : on;
            if (s->keep_up) keep_offer(s);
            else keep_grab(s);
        }
    }
    auto tell = [&](const std::string& n, bool up) {
        if (std::string k = irc_lower(n); !up && s->avatars.erase(k)) avatar_changed(s, k);  // whoever comes with that nick next brings their own
        next_hilight = up, print(s->status, up ? LK::JOIN : LK::QUIT, n + (up ? " is online" : " went offline"), n); };
    if (all) {
        for (auto it = s->online.begin(); it != s->online.end();)
            if (!std::any_of(now.begin(), now.end(), [&](auto& n) { return irc_lower(n) == *it; })) tell(*it, false), it = s->online.erase(it);
            else ++it;
    }
    for (auto& n : now) {
        if (!has_word(opt("server." + s->name, "notify"), n)) continue;
        bool was = s->online.count(irc_lower(n));
        if (on && !was) s->online.insert(irc_lower(n)), tell(n, true);
        if (!on && was) s->online.erase(irc_lower(n)), tell(n, false);
    }
}

// an alias: /name runs its commands with $1..$9, $1-, $*, $nick, $channel, $server; true if it was one
bool Core::alias_run(Buffer* b, const std::string& name, const std::string& args) {
    auto it = cfg.find("alias");
    if (it == cfg.end() || !it->second.count(name) || alias_depth > 4) return false;
    std::vector<std::string> w;
    for (std::string a = args, x = word(a); !x.empty(); x = word(a)) w.push_back(x);
    std::string body = it->second[name], o;
    bool used = false;
    for (size_t i = 0; i < body.size(); i++) {
        if (body[i] != '$' || i + 1 >= body.size()) { o += body[i]; continue; }
        char c = body[i + 1];
        auto is = [&](const char* k) { return body.compare(i + 1, strlen(k), k) == 0; };
        if (c >= '1' && c <= '9') {
            size_t n = c - '1';
            bool rest = i + 2 < body.size() && body[i + 2] == '-';
            if (rest) for (size_t k = n; k < w.size(); k++) o += (k > n ? " " : "") + w[k];
            else if (n < w.size()) o += w[n];
            i += rest ? 2 : 1, used = true;
        } else if (c == '*') o += args, i++, used = true;
        else if (is("nick")) o += b->srv ? b->srv->nick : opt("general", "nick"), i += 4;
        else if (is("channel")) o += b->type == BT::CHANNEL ? b->name : "", i += 7;
        else if (is("server")) o += b->srv ? b->srv->name : "", i += 6;
        else o += '$';
    }
    if (!used && !args.empty()) o += " " + args;
    alias_depth++;
    int id = b->id;
    for (size_t at = 0; at <= o.size();) {  // "/a && /b"
        size_t e = o.find("&&", at);
        std::string c = trim(o.substr(at, e == std::string::npos ? std::string::npos : e - at));
        if (!c.empty() && !(b = by_id(id))) break;  // "/close && ...": the tab is gone, and the rest was meant for it
        if (!c.empty()) exec(b, c[0] == '/' ? c : "/" + c);
        if (e == std::string::npos) break;
        at = e + 2;
    }
    alias_depth--;
    return true;
}

bool Core::more_cmd(Buffer* b, const std::string& cmd, std::string args) {
    if (v3_cmd(b, cmd, args)) return true;
    Server* s = b->srv;
    std::string sec = s ? "server." + s->name : "";
    auto err = [&](const std::string& e) { print(b, LK::ERROR, e); return true; };
    auto info = [&](const std::string& e) { print(b, LK::INFO, e); return true; };
    auto is = [&](std::initializer_list<const char*> l) { return std::any_of(l.begin(), l.end(), [&](const char* x) { return cmd == x; }); };
    auto put = [&](const std::string& k, const std::string& v) { cfg[sec][k] = v, save = true; };
    if (is({"ctcp", "cycle", "setname", "avatar", "halfop", "dehalfop", "kickban", "tempban", "bans", "massop", "massdeop", "massvoice", "massdevoice", "masskick", "lockdown", "unlock", "topicrotate"})) {
        if (!s) return err("Go to a network's tab first");
        if (s->state != SS::CONNECTED && cmd != "topicrotate") return err("Not connected to " + s->name);
    }
    if (is({"hilight", "notify", "perform", "autoconnect"}) && !s) return err("Go to a network's tab first");
    bool in_chan = b->type == BT::CHANNEL;
    bool chat = s && (in_chan || b->type == BT::QUERY) && b->name[0] != '*';
    if (cmd == "spoiler") {  // black on black, as most clients hide one: the webchat shows it on a click, /reveal here
        if (!chat) return err("Go to a channel or a private chat");
        if (trim(args).empty()) return err("/spoiler text");
        return say(b, "\x03" "01,01" + args + "\x0f", LK::MSG), true;
    }
    if (cmd == "reveal") {  // the newest spoiler here (or nick's), in the clear, for you alone and never logged
        std::string n = irc_lower(trim(args));
        for (auto it = b->lines.rbegin(); it != b->lines.rend(); ++it) {
            if (it->kind != LK::MSG && it->kind != LK::ACTION && it->kind != LK::NOTICE) continue;
            if (!n.empty() && irc_lower(it->nick) != n) continue;
            const std::string& t = it->text;
            if (t.find("\x03" "01,01") == std::string::npos && t.find("\x03" "1,1") == std::string::npos) continue;
            std::string clear;
            mirc_walk(t, {}, [&](uint32_t cp, const Style&) { utf8_put(clear, cp); });
            no_log = true;
            print(b, LK::INFO, "Spoiler from " + (it->self ? std::string("you") : it->nick) + ": " + clear);
            no_log = false;
            return true;
        }
        return info(n.empty() ? "No spoiler here" : "No spoiler from " + trim(args) + " here");
    }
    if (cmd == "sv") {
        std::string v = ctcp_version();
        if (trim(args) != "-yes") return info_note(b, v + "   (/sv -yes sends it here)"), true;
        if (!chat) return err("Go to a channel or a private chat");
        return say(b, "is using " + v, LK::ACTION), true;
    }
    if (cmd == "statusbar") {  // items right of the console's status line
        static const std::vector<std::string> ITEMS = {"up", "cpu", "mem", "temp", "lag"};
        auto have = split(opt("general", "statusbar"), ' ');
        have.erase(std::remove(have.begin(), have.end(), ""), have.end());
        auto w = split(irc_lower(trim(args)), ' ');
        w.erase(std::remove(w.begin(), w.end(), ""), w.end());
        const char* usage = "/statusbar on|off (all items), /statusbar up mem (show just these), /statusbar cpu on|off (add or remove). Items: up cpu mem temp lag";
        if (w.empty()) {
            std::string l;
            for (auto& it : ITEMS) l += " " + it + (std::find(have.begin(), have.end(), it) != have.end() ? ":on" : ":off");
            info("Status bar:" + l);
            return info(usage);
        }
        std::string last = w.back();
        bool sw = last == "on" || last == "off";
        if (sw) w.pop_back();
        for (auto& x : w) if (std::find(ITEMS.begin(), ITEMS.end(), x) == ITEMS.end()) return err("No status bar item \"" + x + "\". Usage: " + usage);
        std::vector<std::string> now;
        if (w.empty()) { if (last == "on") now = ITEMS; }                 // /statusbar on|off: all or none
        else if (!sw) now = w;                                             // /statusbar up mem: just those
        else for (auto& x : ITEMS) {                                       // /statusbar cpu off: the others kept
            bool named = std::find(w.begin(), w.end(), x) != w.end(), had = std::find(have.begin(), have.end(), x) != have.end();
            if (named ? last == "on" : had) now.push_back(x);
        }
        std::string v;
        for (auto& x : now) v += (v.empty() ? "" : " ") + x;
        cfg["general"]["statusbar"] = v, save = true, ver++;
        return did("Status bar: " + (v.empty() ? std::string("nothing") : v)), true;
    }
    if (is({"auth", "register", "verify", "oper", "umode"})) {
        if (!s) return err("Go to a network's tab first");
        if (s->state != SS::CONNECTED) return err("Not connected to " + s->name);
    }
    if (cmd == "umode") return send(s, "MODE " + s->nick + (trim(args).empty() ? "" : " " + trim(args))), true;
    if (cmd == "oper") {
        std::string user = word(args), pass = trim(args);
        if (user.empty()) return err("Usage: /oper user [password]");
        if (!pass.empty()) return send(s, "OPER " + user + " :" + pass), true;
        std::string net = s->name;
        return ask(b, "oper password for " + user, [this, net, user](const std::string& p) { if (Server* x = by_name(net); x && x->state == SS::CONNECTED) send(x, "OPER " + user + " :" + p); }), true;
    }
    if (cmd == "auth") {  // log in with SASL now: what a late CAP NEW sasl would do
        if (sasl_pick(s).empty()) return err(s->name + " has no SASL login: /set server." + s->name + ".sasl_user and sasl_pass (or a certificate, /certfp)");
        if (s->caps.count("sasl")) return s->sasl_mech = sasl_pick(s), s->scram_bare.clear(), s->scram_server_sig.clear(), send(s, "AUTHENTICATE " + s->sasl_mech), info("Logging in with SASL " + s->sasl_mech + "..."), true;
        if (s->caps_ls.count("sasl")) return send(s, "CAP REQ :sasl"), info("Asking " + s->name + " for SASL..."), true;  // its ACK starts the login
        return err(s->name + " doesn't offer SASL");
    }
    if (cmd == "register" || cmd == "verify") {  // draft/account-registration
        if (!s->caps.count("draft/account-registration")) return err(s->name + " has no account registration command: try /msg NickServ REGISTER password email");
        if (cmd == "verify") {
            std::string acc = word(args), code = word(args);
            if (acc.empty() || code.empty() || !trim(args).empty()) return err("Usage: /verify account code");
            return send(s, "VERIFY " + acc + " " + code), true;
        }
        std::string mail = word(args);
        if (mail.empty()) mail = "*";
        if (mail == "*" && s->cap_vals["draft/account-registration"].find("email-required") != std::string::npos) return err(s->name + " needs an email: /register you@example.org");
        std::string net = s->name;
        return ask(b, "password for the account " + s->nick, [this, net, mail](const std::string& p) {
            Server* x = by_name(net);
            if (!x || x->state != SS::CONNECTED) return;
            x->reg_pass = p;
            send(x, "REGISTER * " + mail + " :" + p);
        }), true;
    }
    if (cmd == "tabstats") {  // not /stats: that is IRC's, and goes to the server
        int chans = 0, srvs = 0, queries = 0, own = 0, main = 0;
        for (auto& t : bufs) {
            if (t->type == BT::CHANNEL) chans++;
            else if (t->type == BT::STATUS) (t->srv ? srvs : main)++;
            else (t->name[0] == '*' ? own : queries)++;  // *raw, *channels, *guide
        }
        auto count = [](size_t n, const char* one, const char* many) { return std::to_string(n) + " " + (n == 1 ? one : many); };
        std::string text = "iSekur Stats: " + count(bufs.size(), "tab", "tabs");
        const char* sep = ": ";
        auto part = [&](int n, const char* one, const char* many) { if (n) text += sep + count(n, one, many), sep = ", "; };
        part(chans, "channel", "channels"), part(srvs, "server", "servers"), part(queries, "query", "queries"), part(own, "special", "special"), part(main, "main", "main");
        int plugs = 0;
        for (auto& x : PLUGINS) plugs += on(x.name, "enabled");
        text += "; " + count(plugs, "plugin", "plugins");
        if (trim(args) != "-yes") return info_note(b, text), true;
        if (!chat) return err("Go to a channel or a private chat");
        return say(b, text, LK::MSG), true;
    }
    if (cmd == "fold") {  // a network's channels, or the console's tabs, out of the tab list, and back
        if (!s && !console_tabs()) return err("The console has no tabs to hide");
        Buffer* st = head(b);
        fold(st);
        int n = 0;
        for (auto& x : bufs) n += x->srv == s && x.get() != st;
        std::string whose = (s ? s->name : "The console") + "'s ";
        return info(st->collapsed ? whose + std::to_string(n) + " tabs are folded into it (+" + std::to_string(n) + "); /fold again shows them" : whose + "tabs show again");
    }
    if (cmd == "typing") {  // /typing [on|off]: typing_effect
        if (!args.empty() && args != "on" && args != "off") return err("Usage: /typing [on|off]");
        bool t = args.empty() ? !on("general", "typing_effect") : args == "on";
        cfg["general"]["typing_effect"] = t ? "on" : "off", save = true;
        int n = typing_quiet(t);
        did(std::string("Typing effect ") + (t ? "on: messages type themselves out" : "off"));
        return did(t ? "Quiet mode is on as well" + std::string(n ? " in " + std::to_string(n) + " channel" + (n > 1 ? "s" : "") : "") + ": joins, parts, quits, nick changes and mode changes are hidden while typing is on"
                      : n ? "Quiet mode is off again in " + std::to_string(n) + " channel" + (n > 1 ? "s" : "") + " (the ones you made quiet yourself stay quiet)"
                          : "Quiet mode unchanged: the quiet channels were made quiet by you"), true;
    }
    if (is({"cycle", "halfop", "dehalfop", "kickban", "tempban", "bans", "massop", "massdeop", "massvoice", "massdevoice", "masskick", "lockdown", "unlock", "topicrotate", "chanstats", "quiet"}) && !in_chan)
        return err("Only in a channel's tab");

    if (in_chan && is({"kickban", "tempban", "masskick", "massvoice", "massdevoice", "massop", "massdeop", "lockdown", "unlock"})) {  // as iSekur's: told before anything is sent
        bool full = is({"massop", "massdeop", "lockdown", "unlock"});
        auto me = b->nicks.find(irc_lower(s->nick));
        size_t need = s->prefix_chars.find(full ? '@' : '%');
        if (need == std::string::npos) need = s->prefix_chars.find('@');
        if (me == b->nicks.end() || me->second.prefix.empty() || need == std::string::npos || s->prefix_chars.find(me->second.prefix[0]) > need)
            return err("You need to be a channel " + std::string(full ? "operator" : "operator or halfop") + " in " + b->name + " for /" + cmd);
    }

    if (cmd == "about") return about(b), true;
    if (cmd == "sysinfo") {
        static const char* PARTS = " host os cpu load uptime memory flash sd wifi temp ";
        bool tell = false;
        std::vector<std::string> want;
        for (std::string w = word(args); !w.empty(); w = word(args)) {
            for (auto& ch : w) ch = (char)tolower((unsigned char)ch);
            if (w == "-say") tell = true;
            else if (strstr(PARTS, (" " + w + " ").c_str())) want.push_back(w);
            else return err("sysinfo: no part '" + w + "' (" + trim(PARTS) + ", or -say)");
        }
        if (want.empty())
            for (auto& w : split(opt("sysinfo", "parts"), ' ')) if (!w.empty() && strstr(PARTS, (" " + w + " ").c_str())) want.push_back(w);
        std::string o, sep = opt("sysinfo", "separator");
        if (sep.size() >= 2 && sep.front() == '"' && sep.back() == '"') sep = sep.substr(1, sep.size() - 2);  // /set sysinfo.separator " / ": the spaces stay
        for (auto& w : want)
            if (std::string p = sys_part ? sys_part(w) : ""; !p.empty()) o += (o.empty() ? "" : sep) + p;
        if (o.empty()) return err("sysinfo: nothing to show");
        if (!tell) return info(o);
        if (!s || b->type == BT::STATUS) return err("sysinfo: -say needs a channel or a private chat");
        return say(b, o, LK::MSG), true;
    }
    if (cmd == "list") {
        if (!s) return err("Go to a network's tab first");
        std::string a = trim(args), w = word(a);
        if (w == "sort") {
            if (s->list.empty()) return err("Nothing to sort: /list first");
            if (a != "" && a != "name" && a != "users") return err("Usage: /list sort name|users");
            char k = a.empty() ? s->list_sort : a[0];
            s->list_rev = k == s->list_sort ? !s->list_rev : false, s->list_sort = k;
            return list_table(s), true;
        }
        if (w == "filter") {
            if (s->list.empty()) return err("Nothing to filter: /list first");
            return s->list_filter = a, list_table(s), true;
        }
        if (s->state != SS::CONNECTED) return err("Not connected to " + s->name);
        if (s->listing) return err("A list is still coming in");
        if (bufs.size() >= MAX_BUFS && !find(s, "*channels")) return err("Too many tabs: /close some");
        Buffer* t = open(s, BT::QUERY, "*channels");
        t->lines.clear(), ver++;
        if (cast) cast(web_lines(t, "lines", 0, 0));
        select(t);
        s->list_filter.clear();
        print(t, LK::INFO, "Asking " + s->name + " for its channels" + (trim(args).empty() ? "" : " (" + trim(args) + ")") + "...");
        send(s, "LIST" + (trim(args).empty() ? "" : " " + trim(args)));
        return true;
    }
    if (cmd == "servers") {
        if (servers.empty()) return info("No networks: /server host [port] [-tls]");
        static const char* ST[] = {"disconnected", "connecting", "registering", "connected"};
        for (auto& x : servers)
            info(x->name + ": " + opt("server." + x->name, "host") + ":" + opt("server." + x->name, "port") + (opt("server." + x->name, "tls") == "true" ? " tls" : "") + ", " +
                 ST[(int)x->state] + (x->state == SS::CONNECTED ? " as " + x->nick : ""));
        return true;
    }
    if (cmd == "ignore" || cmd == "unignore") {  // mIRC's: /ignore [-pcntidjkx] [-w] [-r] [-u time] [nick|mask [0-9]]
        // types: p private, c channel, n notice, t CTCP, i invite, d DCC, j joins/parts/quits/nicks, k strip colors, x exception
        std::string types, usage = "Usage: /ignore [-pcntidjkx] [-w] [-r] [-u time] [nick|mask [0-9]]  (/help ignore)";
        bool all = false, rm = cmd == "unignore";
        time_t now = time(nullptr), span = 0;
        std::vector<std::string> av = split(args, ' '), rest;
        for (size_t i = 0; i < av.size(); i++) {
            const std::string& a = av[i];
            if (a.empty()) continue;  // /ignore alone: the list
            if (a.size() < 2 || a[0] != '-') { rest.push_back(a); continue; }
            if (a == "-t" && i + 2 < av.size() && parse_span(av[i + 1])) { span = parse_span(av[++i]); continue; }  // the old "-t 2h mask"; -t alone is CTCPs, as in mIRC
            for (size_t j = 1; j < a.size(); j++) {
                char ch = a[j];
                if (ch == 'w') all = true;
                else if (ch == 'r') rm = true;
                else if (ch == 'l') {}  // list: what no mask does anyway
                else if (ch == 'u') {   // -u60 or -u 2h; a bare number is seconds, as in mIRC
                    std::string v = j + 1 < a.size() ? a.substr(j + 1) : i + 1 < av.size() ? av[++i] : "";
                    span = v.find_first_not_of("0123456789") == std::string::npos ? atol(v.c_str()) : parse_span(v);
                    if (v.empty() || span <= 0 || span > 100000000LL * 604800) return err(usage + "  (time: 60, 30m, 2h, 1d12h)");
                    break;
                } else if (strchr("pcntidjkx", ch)) { if (types.find(ch) == std::string::npos) types += ch; }
                else return err(usage);
            }
        }
        if (!all && !s) return err("Ignores are per network: use it in one of its tabs, or -w for every network");
        std::string isec = all ? "general" : sec, where = all ? "every network" : s->name;
        std::vector<std::string> masks;  // the live entries: one that ran out is dropped here
        for (auto& e : split(opt(isec, "ignore"), ' ')) {
            time_t until;
            ign_mask(e, &until);
            if (!until || until > now) masks.push_back(e);
        }
        if (rest.empty()) {
            std::string shown;
            for (auto& e : masks) {
                time_t until;
                std::string ty, m = ign_mask(e, &until, &ty);
                shown += (shown.empty() ? "" : " ") + m + (ty != "pcntid" ? " [" + ty + "]" : "") + (until ? " (" + fmt_dur((long)(until - now)) + " left)" : "");
            }
            std::string there;  // soju's own list (bouncer_ignores)
            if (!all) for (auto& n : s->blocked) there += (there.empty() ? "" : " ") + n;
            if (!masks.empty() || there.empty()) info(masks.empty() ? "Ignore list on " + where + " is empty" : "Ignoring on " + where + ": " + shown);
            if (!there.empty()) info("Ignoring on " + where + ", kept by the bouncer: " + there);
            if (!all && !opt("general", "ignore").empty()) info("On every network too: /ignore -lw");
            return true;
        }
        std::string mask = rest[0], who = mask;
        if (who.size() > 4 && who.compare(who.size() - 4, 4, "!*@*") == 0) who.resize(who.size() - 4);
        // bouncer_ignores: a nick and nothing else goes on soju's list, not the settings', and off it too: the other clients
        // there follow. Masks, types and times stay here, soju has none
        bool plain = s && !all && s->blocks && s->state == SS::CONNECTED && rest.size() == 1 && who.find_first_of("*?!@:,") == std::string::npos && s->chantypes.find(who[0]) == std::string::npos;
        bool there = plain && s->blocked.count(irc_lower(who));
        auto block = [&](const char* v) { send(s, "METADATA " + who + " SET soju.im/blocked " + v); };  // its METADATA back says it's done
        if (!rm && plain && types.empty() && !span) {
            if (there) return info(who + " is ignored on " + where + " already, by the bouncer");
            return block("1"), true;
        }
        if (rest.size() > 1) {  // nick N: their address, as the nicklists know it
            const std::string& n = rest[1];
            if (n.size() != 1 || !isdigit((unsigned char)n[0])) return err(usage);
            std::string uh;
            for (auto& o : bufs)
                if (s && o->srv == s)
                    if (auto f = o->nicks.find(irc_lower(mask)); f != o->nicks.end() && !f->second.host.empty()) { uh = f->second.host; break; }
            if (uh.empty()) return err("No address known for " + mask + " (/whois it, or join a channel with it)");
            mask = ign_addr(mask, uh, n[0] - '0');
        } else if (mask.find('!') == std::string::npos && mask.find('@') == std::string::npos) mask += "!*@*";
        auto it = std::find_if(masks.begin(), masks.end(), [&](const std::string& e) { return irc_lower(ign_mask(e)) == irc_lower(mask); });
        if (rm) {
            if (there) block("0");
            if (it == masks.end()) return there ? true : err(mask + " is not ignored on " + where);  // in the settings as well: off both
            masks.erase(it);
        } else {  // again: the new types and time (or for good) replace the old
            std::string e = mask + (types.empty() || types == "pcntid" ? "" : "," + types) + (span ? "=" + std::to_string((long long)(now + span)) : "");
            if (it == masks.end()) masks.push_back(e);
            else *it = e;
        }
        std::string joined;
        for (auto& m : masks) joined += (joined.empty() ? "" : " ") + m;
        cfg[isec]["ignore"] = joined, save = true;
        std::string what = types.empty() || rm ? "" : types == "x" ? " (an exception: never ignored)" : " (" + types + ")";
        return did((rm ? "No longer ignoring " : types == "x" ? "Never ignoring " : "Ignoring ") + mask + what + " on " + where + (span && !rm ? " for " + fmt_dur((long)span) : "") + " (saved)"), true;
    }
    if (cmd == "hilight") {
        std::string op = word(args), w = word(args), l = opt(sec, "hilight_words");
        if (op.empty()) return info(l.empty() ? "Highlighting only your nick on " + s->name + " (/hilight add word)" : "Highlighting on " + s->name + " your nick and: " + l);
        if ((op != "add" && op != "del") || w.empty()) return err("Usage: /hilight [add|del] word");
        put("hilight_words", edit_words(l, w, op == "add"));
        return did((op == "add" ? "Highlighting " : "No longer highlighting ") + w + " on " + s->name + " (saved)"), true;
    }
    if (cmd == "notify") {
        std::string op = word(args), l = opt(sec, "notify");
        if (op.empty()) {
            if (l.empty()) return info("Nobody on /notify for " + s->name + ": /notify add nick");
            std::string up, down;
            for (auto& n : split(l, ' ')) if (!n.empty()) (s->online.count(irc_lower(n)) ? up : down) += " " + n;
            return info("/notify on " + s->name + (s->state != SS::CONNECTED ? " (not connected):" + up + down : ": online" + (up.empty() ? std::string(" none") : up) + " \u00b7 offline" + (down.empty() ? std::string(" none") : down)));
        }
        if ((op != "add" && op != "del") || trim(args).empty()) return err("Usage: /notify [add|del] nick [nick...]");
        std::string was = args;  // the nicks, for what is said after
        for (std::string n = word(args); !n.empty(); n = word(args)) {
            l = edit_words(l, n, op == "add");
            if (op == "del") s->online.erase(irc_lower(n));
            if (s->state == SS::CONNECTED && s->monitor) send(s, std::string("MONITOR ") + (op == "add" ? "+ " : "- ") + n);
        }
        if (split(l, ' ').size() > 100) return err("At most 100 nicks");
        put("notify", l), s->ison_at = 0;
        return did((op == "add" ? "Watching " : "No longer watching ") + trim(was) + " on " + s->name + " (saved)"), true;
    }
    if (cmd == "alias") {
        std::string n = irc_lower(word(args));
        auto& al = cfg["alias"];
        if (n.empty()) {
            if (al.empty()) return info("No aliases: /alias ns /msg NickServ $* makes /ns, see /help alias");
            info("Aliases (/alias del name removes one):");
            for (auto& [k, v] : al) info("  /" + k + " = " + perform_show(v));
            return true;
        }
        if (n == "del") {
            std::string d = irc_lower(word(args));
            if (!al.erase(d)) return err("No alias /" + d);
            save = true;
            if (cast) cast(web_cmds());
            return did("Removed the alias /" + d + " (saved)"), true;
        }
        if (std::any_of(COMMANDS.begin(), COMMANDS.end(), [&](auto& c) { return n == c.name; })) return err("/" + n + " is iSekur's own: pick another name");
        if (!std::all_of(n.begin(), n.end(), [](unsigned char c) { return isalnum(c) || c == '_' || c == '-'; }) || n.size() > 32) return err("A name is letters, digits, - and _");
        if (trim(args).empty()) return al.count(n) ? info("/" + n + " = " + perform_show(al[n])) : err("No alias /" + n + ": /alias " + n + " /command makes it");
        if (al.size() >= 50 && !al.count(n)) return err("At most 50 aliases");
        bool had = al.count(n);
        al[n] = trim(args), save = true;
        if (cast) cast(web_cmds());
        return did((had ? "Changed /" : "Made /") + n + " = " + perform_show(al[n]) + " (saved)"), true;
    }
    if (cmd == "perform") {  // /perform [add <command> | set N <command> | del N | move N M | preset <name>]: run on connect, before autojoin
        std::vector<std::string> pl;  // the setting is "/cmd && /cmd"
        for (std::string v = opt(sec, "perform"); !v.empty();) {
            size_t e = v.find("&&");
            std::string c = trim(v.substr(0, e));
            v = e == std::string::npos ? "" : v.substr(e + 2);
            if (!c.empty()) pl.push_back(c[0] == '/' ? c : "/" + c);
        }
        auto keep = [&](const std::string& said) {
            std::string o;
            for (auto& c : pl) o += (o.empty() ? "" : " && ") + c;
            put("perform", o);
            did(said + " (saved)");
        };
        std::string full = trim(args), sub = irc_lower(word(args)), a1 = trim(args);
        if (full == "\"\"") return pl.clear(), keep("Nothing runs when " + s->name + " connects now"), true;
        if (sub.empty()) {
            if (pl.empty()) info("Nothing runs when " + s->name + " connects: /perform add /msg Bot ident pass, or /perform preset undernet|quakenet|eggdrop|idlerpg");
            else info("On connect to " + s->name + ", before autojoin:");
            for (size_t i = 0; i < pl.size(); i++) info("  " + std::to_string(i + 1) + ". " + perform_show(pl[i]));
            return true;
        }
        if (sub != "add" && sub != "set" && sub != "del" && sub != "move" && sub != "preset") return put("perform", full), info("Saved: run at every connect to " + s->name), true;  // /perform /msg Bot ident pass: all of it at once
        std::string n1 = sub == "set" || sub == "del" || sub == "move" ? word(args) : "";
        int n = atoi(n1.c_str());
        bool has_n = n >= 1 && n <= (int)pl.size();
        std::string c = trim(args);
        if (!c.empty() && c[0] != '/') c = "/" + c;
        if (c.find("&&") != std::string::npos) return err("One command at a time, without && in it (it separates them in /set)");
        if (sub == "add" && !c.empty()) return pl.push_back(c), keep("Added to " + s->name + "'s on-connect commands: " + perform_show(c)), true;
        if (sub == "set" && has_n && !c.empty()) return pl[n - 1] = c, keep(s->name + "'s on-connect command " + n1 + ": " + perform_show(c)), true;
        if (sub == "del" && has_n) return pl.erase(pl.begin() + n - 1), keep("Removed " + s->name + "'s on-connect command " + n1), true;
        if (sub == "move" && has_n && !trim(args).empty()) {
            int to = std::max(1, std::min((int)pl.size(), atoi(trim(args).c_str())));
            std::string m = pl[n - 1];
            pl.erase(pl.begin() + n - 1), pl.insert(pl.begin() + to - 1, m);
            return keep(s->name + "'s on-connect command " + n1 + " is now " + std::to_string(to)), true;
        }
        if (sub == "preset" && !a1.empty()) {  // asks for what the line needs, adds it; X and Q also set +x
            struct P { const char *name, *title, *tgt, *verb; bool user; };
            static const P presets[] = {
                {"undernet", "Undernet X login", "x@channels.undernet.org", "login", true},
                {"quakenet", "QuakeNet Q login", "Q@CServe.quakenet.org", "AUTH", true},
                {"eggdrop", "Eggdrop ident", "", "ident", false},
                {"idlerpg", "IdleRPG login", "", "LOGIN", true},
            };
            const P* p = nullptr;
            for (auto& x : presets) if (irc_lower(a1) == x.name) p = &x;
            if (!p) return err("No preset " + a1 + ": undernet, quakenet, eggdrop or idlerpg");
            std::vector<std::string> inf = {std::string("Sent to ") + (*p->tgt ? p->tgt : "the bot"), "each time " + s->name + " connects, before autojoin.",
                                            "Saved in the settings."};
            std::string net = s->name;
            auto finish = [this, b, net, p](const std::string& bot, const std::string& user, const std::string& pw) {
                if (pw.empty()) return;
                exec(b, "/perform add /msg " + bot + " " + p->verb + (p->user ? " " + user : "") + " " + pw);
                std::string sc = "server." + net, u = opt(sc, "umodes");
                if (!*p->tgt || u.find('x') != std::string::npos) return;  // X and Q: +x hides your host before the joins
                size_t sg = u.find_last_of("+-");
                u += u.empty() ? "+x" : sg != std::string::npos && u[sg] == '-' ? "+x" : "x";
                cfg[sc]["umodes"] = u, save = true;
                did(net + "'s user modes on connect: " + u + " (saved)");
            };
            auto ask_pw = [this, b, p, inf, finish](const std::string& bot, const std::string& user) {
                ask(b, "password", [finish, bot, user](const std::string& pw) { finish(bot, user, pw); }, true, p->title, inf);
            };
            auto ask_user = [this, b, p, inf, ask_pw](const std::string& bot) {
                if (!p->user) return ask_pw(bot, "");
                ask(b, "username", [ask_pw, bot](const std::string& u) { if (!u.empty()) ask_pw(bot, u); }, false, p->title, inf);
            };
            if (*p->tgt) ask_user(p->tgt);
            else ask(b, "bot's nick", [ask_user](const std::string& bot) { if (!bot.empty()) ask_user(bot); }, false, p->title, inf);
            return true;
        }
        return err("Usage: /perform [add <command> | set N <command> | del N | move N M | preset undernet|quakenet|eggdrop|idlerpg]");
    }
    if (cmd == "autoconnect") {
        if (args != "on" && args != "off") return info(s->name + (opt(sec, "autoconnect") == "false" ? " doesn't connect" : " connects") + " when iSekur starts (/autoconnect on|off)");
        put("autoconnect", args == "on" ? "true" : "false");
        return did(s->name + (args == "on" ? " connects" : " no longer connects") + " when iSekur starts (saved)"), true;
    }
    if (cmd == "ctcp") {
        std::string to = word(args), what = word(args);
        if (to.empty() || what.empty()) return err("Usage: /ctcp nick VERSION|PING|TIME|... [args]");
        for (auto& c : what) c = (char)toupper((unsigned char)c);
        if (what == "PING" && args.empty()) args = std::to_string(now_ms());
        send(s, "PRIVMSG " + to + " :\1" + what + (args.empty() ? "" : " " + args) + "\1"), s->ctcp_buf = b->id;  // the reply shows here
        return info("CTCP " + what + " sent to " + to);
    }
    if (cmd == "cycle") return send(s, "PART " + b->name), send(s, "JOIN " + b->name + (b->key.empty() ? "" : " " + b->key)), true;
    if (cmd == "setname") {
        if (args.empty()) return err("Usage: /setname new real name");
        if (!s->caps.count("setname")) return err(s->name + " can't change it without reconnecting: /set general.realname, then /reconnect");
        return send(s, "SETNAME :" + args), true;
    }
    if (cmd == "avatar") {
        if (!son(s, "avatars")) return err("Avatars are off here: /set avatars on");
        if (!s->has_avatars()) return err(s->name + " has no avatars");
        std::string a = word(args);
        if (a.empty()) a = s->nick;
        if (irc_lower(a) == "off") {
            bool had = s->avatars.count(irc_lower(s->nick)) || !s->av_sent.empty();
            avatar_keep(s, "off"), avatar_send(s);
            return did(had ? "Your picture on " + s->name + " is gone" : "You have no picture on " + s->name), true;
        }
        if (a.find("://") != std::string::npos) {  // kept once the server takes it (761)
            if (!avatar_ok(a)) return err("A picture is an https:// address, up to 480 characters");
            s->av_sent.clear(), s->av_ask.insert(irc_lower(s->nick)), avatar_put(s, a);  // cleared: sent even if it's the same, for the answer
        } else s->av_ask.insert(irc_lower(a)), send(s, "METADATA " + a + " GET avatar");
        return true;
    }
    if (cmd == "grep") {
        bool all = args.rfind("-all", 0) == 0;
        std::string q = irc_lower(trim(all ? args.substr(4) : args));
        if (q.empty()) return err("Usage: /grep [-all] text");
        std::vector<std::string> hits;
        for (auto& bp : bufs) {
            if (!all && bp.get() != b) continue;
            for (auto& l : bp->lines)
                for (auto& row : l.badge_kind == 'w' || l.badge_kind == 'h' ? split(l.text, '\n') : std::vector<std::string>{l.text})  // a whois or /help: the row that has it
                    if (irc_lower(row).find(q) != std::string::npos || irc_lower(l.nick).find(q) != std::string::npos)
                        hits.push_back((all ? bp->name + " " : "") + fmt_time(l.ts, "%H:%M") + " " + (l.nick.empty() ? "" : "<" + l.nick + "> ") + row);
        }
        no_log = true;  // results are shown, never written to the log
        info("--- " + std::to_string(hits.size()) + (hits.size() == 1 ? " match" : " matches") + " for \"" + q + "\"" + (hits.size() > 50 ? ", the last 50" : "") + " ---");
        for (size_t i = hits.size() > 50 ? hits.size() - 50 : 0; i < hits.size(); i++) info("  " + hits[i]);
        no_log = false;
        return true;
    }
    if (cmd == "mute") {
        if (!s || b->type == BT::STATUS) return err("Only in a channel or a private chat");
        bool m = args == "on" ? true : args == "off" ? false : !b->muted;
        b->muted = m, put("mute", edit_words(opt(sec, "mute"), irc_lower(b->name), m)), changed(b);
        return did(b->name + (m ? " muted: no hilights or alerts from it (saved)" : " unmuted: hilights and alerts are back (saved)")), true;
    }
    if (cmd == "quiet") {
        char q = args == "off" ? 0 : args == "smart" ? 's' : args == "all" || args == "on" ? 'a' : b->quiet ? 0 : 'a';
        b->quiet = q, b->quiet_typing = false, changed(b);
        return info(q == 'a' ? "Quiet mode on: joins, parts, quits, nick changes and mode changes are hidden here" : q == 's' ? "Quiet mode smart: joins, parts, quits, nick changes and mode changes show only for people who spoke in the last 5 minutes" : "Quiet mode off: showing joins, parts, quits, nick changes and mode changes");
    }
    if (cmd == "win") {
        if (Buffer* t = by_num(args.substr(0, args.find(' ')))) select(t);  // as iSekur's: says nothing when there is no such tab
        return true;
    }
    if (cmd == "move") {  // as iSekur's: this tab to place N among its network's tabs, a network's tab (with its tabs) among the networks
        int n = atoi(args.c_str());
        if (n < 1 || !s) return err("Usage: /move N, in a server, channel or query tab");
        if (b->type == BT::STATUS) {  // before the N'th other network, or after the last; kept as store.order servers
            std::vector<std::unique_ptr<Buffer>> mine, rest;
            for (auto& p : bufs) (p->srv == s ? mine : rest).push_back(std::move(p));
            size_t pos = 0;
            int seen = 0;
            for (size_t i = 0; i < rest.size(); i++) {
                if (rest[i]->srv && rest[i]->type == BT::STATUS && ++seen == n) { pos = i; break; }
                if (rest[i]->srv || pos == i) pos = i + 1;  // after the last network's tabs (the home tab and those under it stay first)
            }
            rest.insert(rest.begin() + (long)pos, std::make_move_iterator(mine.begin()), std::make_move_iterator(mine.end()));
            bufs = std::move(rest);
            std::vector<Server*> ord;
            std::string v;
            for (auto& p : bufs) if (p->srv && p->type == BT::STATUS) ord.push_back(p->srv), v += (v.empty() ? "" : ",") + p->srv->name;
            auto rank = [&](auto& x) { return std::find(ord.begin(), ord.end(), x.get()) - ord.begin(); };
            std::stable_sort(servers.begin(), servers.end(), [&](auto& x, auto& y) { return rank(x) < rank(y); });
            if (opt("store.order", "servers") != v) cfg["store.order"]["servers"] = v, save = true;
        } else {
            auto it = std::find_if(bufs.begin(), bufs.end(), [&](auto& x) { return x.get() == b; });
            auto keep = std::move(*it);
            bufs.erase(it);
            size_t pos = 0;  // after the N-1'th of its network's other tabs, or its last
            int seen = 0;
            for (size_t i = 0; i < bufs.size(); i++)
                if (bufs[i]->srv == s && (bufs[i]->type == BT::STATUS || seen++ < n - 1)) pos = i + 1;
            keep->placed = true;  // autosort leaves it where you put it
            bufs.insert(bufs.begin() + (long)pos, std::move(keep));
            // the autojoin list follows the tabs: the channels join in their order at the next start
            std::string aj = opt(sec, "autojoin");
            std::vector<std::string> l;
            for (auto& x : split(aj, ',')) if (!trim(x).empty()) l.push_back(trim(x));
            auto at = [&](const std::string& e) {
                std::string chan;
                for (size_t i = 0; i < bufs.size(); i++)
                    if (bufs[i]->srv == s && bufs[i]->type == BT::CHANNEL && irc_lower(bufs[i]->name) == irc_lower(word(chan = e))) return i;
                return bufs.size();
            };
            std::stable_sort(l.begin(), l.end(), [&](auto& x, auto& y) { return at(x) < at(y); });
            std::string o;
            for (auto& e : l) o += (o.empty() ? "" : ",") + e;
            if (!l.empty() && o != aj) cfg[sec]["autojoin"] = o, save = true;
        }
        ver++;
        if (cast) cast(web_order());
        return true;
    }
    if (cmd == "rawlog") {
        if (!s) return err("/rawlog is per server: use it in that server's tabs");
        Buffer* r = find(s, "*raw");
        if (trim(args) == "off" || (trim(args) != "on" && r)) return r ? (close(r), true) : info("Raw log is off");
        if (!r && bufs.size() >= MAX_BUFS) return err("Too many tabs: /close some");
        bool fresh = !r;
        select(r = open(s, BT::QUERY, "*raw"));
        s->raw_id = r->id;
        if (fresh) print(r, LK::INFO, "Raw log of " + s->name + ": every line from the server (\xe2\x86\x90) and to it (\xe2\x86\x92), passwords blanked. /rawlog off or closing this tab stops it");
        return true;
    }
    // ---- channel ops
    std::string ch = b->name;
    if (cmd == "halfop" || cmd == "dehalfop") {
        std::vector<std::string> who;
        for (auto& x : split(args, ' ')) if (!x.empty()) who.push_back(x);
        if (who.empty()) return err("Usage: /" + cmd + " nick ...");
        for (size_t i = 0; i < who.size(); i += 4) {
            std::string modes, list;
            for (size_t k = i; k < who.size() && k < i + 4; k++) modes += 'h', list += " " + who[k];
            send(s, "MODE " + ch + (cmd == "halfop" ? " +" : " -") + modes + list);
        }
        return true;
    }
    if (cmd == "kickban" || cmd == "tempban") {
        std::string n = word(args), mins = cmd == "tempban" ? word(args) : "";
        int m = atoi(mins.c_str());
        if (n.empty() || (cmd == "tempban" && (m < 1 || m > 10080))) return err(cmd == "tempban" ? "Usage: /tempban nick minutes(1-10080) [reason]" : "Usage: /kickban nick [reason]");
        std::string mask = mask_of(n);  // nick!*@*, or *!*@host once the nicklist knows it (userhost-in-names, WHOX, JOIN)
        if (auto it = b->nicks.find(irc_lower(n)); it != b->nicks.end() && it->second.host.find('@') != std::string::npos) mask = "*!*@" + it->second.host.substr(it->second.host.find('@') + 1);
        if (cmd == "tempban" && tempbans.size() >= 50) return err("50 temp bans are pending already");
        send(s, "MODE " + ch + " +b " + mask), send(s, "KICK " + ch + " " + n + (args.empty() ? "" : " :" + args));
        if (cmd == "tempban") {
            tempbans.push_back({s->name, ch, mask, time(nullptr) + m * 60});
            info("Unbanned in " + mins + " minutes (while the board runs)");
        }
        return true;
    }
    if (cmd == "bans") {  // /bans [b|e|I|q]: bans, exceptions, invite exceptions, quiets
        std::string k = trim(args).empty() ? "b" : trim(args);
        if (k.size() != 1 || !strchr("beIq", k[0])) return err("Usage: /bans [b|e|I|q]  (bans, exceptions, invite exceptions, quiets)");
        return send(s, "MODE " + ch + " +" + k), true;
    }
    if (is({"massop", "massdeop", "massvoice", "massdevoice", "masskick"})) {
        bool yes = args.rfind("-yes", 0) == 0;
        if (yes) args = trim(args.substr(4));
        char md = cmd.find("op") != std::string::npos ? 'o' : 'v', sign = cmd.find("de") != std::string::npos ? '-' : '+';
        std::vector<std::string> who;
        for (auto& [k, e] : b->nicks) {
            if (k == irc_lower(s->nick)) continue;
            bool op = e.prefix.find_first_of("~&@%") != std::string::npos;
            bool has = e.prefix.find(md == 'o' ? '@' : '+') != std::string::npos;
            if (cmd == "masskick" ? !op : sign == '+' ? !has : has) who.push_back(e.nick);
        }
        if (who.empty()) return info("Nobody to " + cmd.substr(4) + " here");
        if (cmd == "masskick") {
            if (!yes) return info("That kicks " + std::to_string(who.size()) + " users (all but ops and halfops): /masskick -yes" + (args.empty() ? "" : " " + args));
            for (auto& n : who) send(s, "KICK " + ch + " " + n + (args.empty() ? "" : " :" + args));
            return info("Kicking " + std::to_string(who.size()) + " (through flood control: it takes a while)");
        }
        for (size_t i = 0; i < who.size(); i += 3) {  // MODES: 3 a line, every ircd takes that
            std::string ms(1, sign), ns;
            for (size_t k = i; k < who.size() && k < i + 3; k++) ms += md, ns += " " + who[k];
            send(s, "MODE " + ch + " " + ms + ns);
        }
        return info(std::to_string(who.size()) + " to " + cmd.substr(4));
    }
    if (cmd == "lockdown") return send(s, "MODE " + ch + " +mntsi"), info("Locked: moderated, invite only, secret. /unlock lifts it");
    if (cmd == "unlock") return send(s, "MODE " + ch + " -msi"), true;
    if (cmd == "topicrotate") {
        auto it = std::find_if(rotates.begin(), rotates.end(), [&](auto& r) { return r.net == s->name && irc_lower(r.chan) == irc_lower(ch); });
        if (args.empty()) return info(it == rotates.end() ? "No topic rotation in " + ch : "Every " + std::to_string(it->every) + " min: " + std::to_string(it->topics.size()) + " topics");
        if (args == "off") { if (it != rotates.end()) rotates.erase(it); return info("Topic rotation off"); }
        int m = atoi(word(args).c_str());
        std::vector<std::string> t;
        for (auto& x : split(args, '|')) if (!trim(x).empty()) t.push_back(trim(x));
        if (m < 1 || m > 1440 || t.empty()) return err("Usage: /topicrotate minutes(1-1440) topic | topic ... | off");
        if (it != rotates.end()) rotates.erase(it);
        rotates.push_back({s->name, ch, t, m, 0, 0});
        return info("Topic rotation: " + std::to_string(t.size()) + " topics, one every " + std::to_string(m) + " minutes (while the board runs)");
    }
    if (cmd == "chanstats") {
        int ops = 0, half = 0, voice = 0, plain = 0, away = 0;
        for (auto& [k, e] : b->nicks) {
            char p = e.prefix.empty() ? 0 : e.prefix[0];
            (p == '@' || p == '&' || p == '~' ? ops : p == '%' ? half : p == '+' ? voice : plain)++;
            away += e.away;
        }
        auto out = [&](const std::string& k, const std::string& v) { info("\x03" "11" + k + "\x0f " + v); };  // as iSekur: a cyan label, then the value
        out("\x02" + ch, "on " + net_label(s));
        out("Users:", std::to_string(b->nicks.size()) + "  (" + std::to_string(ops) + " ops, " + std::to_string(half) + " halfops, " + std::to_string(voice) + " voiced, " + std::to_string(plain) + " regular; " + std::to_string(away) + " away)");
        out("Modes:", b->modes.empty() ? "none" : "+" + b->modes);
        out("Topic:", b->topic.empty() ? "none" : b->topic + "\x0f");
        for (auto& x : tempbans) if (x.net == s->name && irc_lower(x.chan) == irc_lower(ch)) out("Temp ban:", x.mask + ", lifted in " + std::to_string((x.at - time(nullptr) + 59) / 60) + " min");
        return true;
    }
    return false;
}

int Core::typing_quiet(bool t) {
    int n = 0;
    for (auto& x : bufs) {
        if (x->type != BT::CHANNEL) continue;
        if (t && !x->quiet) x->quiet = 'a', x->quiet_typing = true, n++;
        else if (!t && x->quiet_typing) x->quiet = 0, x->quiet_typing = false, n++;
        else continue;
        changed(x.get());
    }
    return n;
}

void Core::raw_show(Server* s, const char* dir, std::string l) {  // /rawlog's tab, while it is open
    Buffer* r = by_id(s->raw_id);
    if (!r) { s->raw_id = 0; return; }
    std::string up = l.substr(0, 40);
    for (auto& c : up) c = (char)toupper((unsigned char)c);
    for (const char* p : {"PASS ", "AUTHENTICATE ", "OPER ", "PRIVMSG NICKSERV :IDENTIFY", "NS IDENTIFY", "PRIVMSG NICKSERV :REGISTER", "REGISTER "})
        if (up.rfind(p, 0) == 0) { l = l.substr(0, strlen(p)) + "***"; break; }  // a password never shows
    print(r, LK::INFO, dir + l);
}

// /list's table, busiest first (or by name, /list sort), as iSekur's *channels:
//    #   Channel          Users  Topic
//    1.  #linux            1834  [+nt] Welcome to ...
// The header ('t') and the rows ('l') are plain text: a channel's name has no spaces, so the screens read the columns back, color
// them in the theme and keep a long topic in its own column (Tui::chat, listRow in web/index.html)
void Core::list_table(Server* s) {
    Buffer* b = open(s, BT::QUERY, "*channels");
    b->lines.clear(), ver++;
    if (cast) cast(web_lines(b, "lines", 0, 0));
    auto out = [&](const std::string& t, char kind = 0) { next_badge = kind, print(b, LK::INFO, t); };
    auto& L = s->list;
    bool by_name = s->list_sort == 'n', rev = s->list_rev;
    std::sort(L.begin(), L.end(), [&](auto& a, auto& z) {
        if (by_name) { std::string an = irc_lower(a.chan), zn = irc_lower(z.chan); return rev ? an > zn : an < zn; }
        return a.users != z.users ? (rev ? a.users < z.users : a.users > z.users) : a.chan < z.chan;
    });
    std::vector<const Server::ListEntry*> V;  // the rows shown: all, or those the filter matches
    std::string f = s->list_filter;
    for (auto& c : f) c = (char)tolower((unsigned char)c);  // ponytail: ASCII case folding, UTF-8 matches as typed
    for (auto& e : L) {
        if (f.empty()) { V.push_back(&e); continue; }
        std::string hay = e.chan + " " + e.topic;
        for (auto& c : hay) c = (char)tolower((unsigned char)c);
        if (hay.find(f) != std::string::npos) V.push_back(&e);
    }
    auto len = [](const std::string& t) { size_t n = 0; for (size_t i = 0; i < t.size();) n += (size_t)cp_width(utf8_next(t, i)); return n; };  // in columns: an emoji in a channel's name takes two
    auto pad = [&](const std::string& t, size_t w) { return t + std::string(w > len(t) ? w - len(t) : 0, ' '); };
    auto lpad = [&](const std::string& t, size_t w) { return std::string(w > len(t) ? w - len(t) : 0, ' ') + t; };
    long total = 0;
    size_t nw = by_name ? 9 : 7;  // "Channel ▼"
    for (auto* e : V) total += e->users, nw = std::max(nw, std::min<size_t>(len(e->chan), 30));
    // the tab keeps general.scrollback lines: the rows that fit, with the header and the footer
    size_t room = (size_t)std::clamp(atoi(opt("general", "scrollback").c_str()), 50, 1000) - 3;
    const size_t shown = std::min(V.size(), room), rw = std::to_string(std::max<size_t>(shown, 1)).size() + 1;
    out("\x02" "Channels on " + net_label(s) + "\x02  \x03" "14" + std::to_string(V.size()) +
        (V.size() == 1 ? " channel, " : " channels, ") + std::to_string(total) + " users" +
        (f.empty() ? std::string() : " matching \x0f\x02" + s->list_filter + "\x0f\x03" "14 (of " + std::to_string(L.size()) + ")") +
        (s->list_seen > L.size() ? "\x03" "14, the busiest " + std::to_string(L.size()) + " of " + std::to_string(s->list_seen) + " kept" : std::string()));
    if (V.empty()) {
        out("\x03" "14" + std::string(f.empty() ? "Nothing matched. /list alone lists them all, /list *word* asks for some"
                                               : "No channel or topic has that. Type another word, or /list filter alone shows all"));
        return;
    }
    const char* arrow = rev ? " ▲" : " ▼";  // ▼ the usual order: users high to low, names A-Z; ▲ reversed
    std::string head = " " + lpad("#", rw) + "  " + pad(std::string("Channel") + (by_name ? arrow : ""), nw) + "  " +
                       lpad(std::string("Users") + (by_name ? "" : arrow), 7) + "  Topic";
    out(head, 't');
    for (size_t i = 0; i < shown; i++) {
        auto& e = *V[i];
        out(" " + lpad(std::to_string(i + 1) + ".", rw) + "  " + pad(e.chan, nw) + "  " + lpad(std::to_string(e.users), 7) + "  " + e.topic, 'l');
    }
    out("\x03" "14" + (shown < V.size() ? "The first " + std::to_string(shown) + " of " + std::to_string(V.size()) + " · " : std::string()) +
        "/join #channel · /list sort name|users · type a word here to filter by name or topic, /list filter alone clears it");
}

// /split [side|stack|auto] [N|name|off]: a second tab beside the focused one (the SSH console's)
void Core::split_cmd(Buffer* b, const std::string& args) {
    auto label = [&](Buffer* t) { return num_tag(t) + (t == home ? "iSekur" : t->name); };
    std::string a;
    int mode = -1;
    for (auto& w : split(args, ' ')) {
        std::string lw = irc_lower(w);
        if (lw == "side") mode = 1;
        else if (lw == "stack") mode = 2;
        else if (lw == "auto") mode = 0;
        else if (!w.empty()) a += (a.empty() ? "" : " ") + w;
    }
    static const char* how[] = {" by the window's width", " side by side", " one over the other"};
    if (mode >= 0) split_mode = mode, ver++;
    if (mode >= 0 && a.empty() && split_buf) return did(std::string("Split") + how[mode] + " now");
    if (irc_lower(a) == "off") {
        split_buf ? did("Split closed") : print(b, LK::INFO, "Not split");
        split_buf = nullptr, ver++;
        return;
    }
    Buffer* t = nullptr;
    if (a.empty()) {
        if (split_buf) return print(b, LK::INFO, "Split with " + label(split_buf) + ": Alt+O or a click switches panes, /unsplit closes it");
        size_t i = 0;
        while (bufs[i].get() != active) i++;
        if (bufs.size() > 1) t = bufs[(i + 1) % bufs.size()].get();  // the next tab
    } else if (a.find_first_not_of("0123456789") == std::string::npos) {
        t = by_num(a);
    } else {
        for (auto& x : bufs) if (!t && x->srv == b->srv && irc_lower(x->name) == irc_lower(a)) t = x.get();  // this network's first
        for (auto& x : bufs) if (!t && irc_lower(x->name) == irc_lower(a)) t = x.get();
    }
    if (!t) return print(b, LK::ERROR, a.empty() ? "Only one tab: nothing to split with" : "No tab " + a);
    if (t == active) return print(b, LK::ERROR, "That's the tab you're in: /split another");
    split_buf = t, ver++;
    did("Split with " + label(t) + std::string(how[split_mode]) + ": Alt+O or a click switches panes, /unsplit closes it");
}

// ponytail: a nick renamed since is ranked under its old name only, so it goes by name until it speaks again
std::map<std::string, long long> nick_rank(const Buffer& b) {
    std::map<std::string, long long> r;
    long long age = 0;
    auto put = [&](const std::string& n, long long tier) {  // a nick keeps its best: the lowest tier, then the newest line
        long long v = tier * 1000000000LL + age;
        auto [it, fresh] = r.try_emplace(irc_lower(n), v);
        if (!fresh) it->second = std::min(it->second, v);
    };
    for (auto it = b.lines.rbegin(); it != b.lines.rend(); ++it, age++) {
        const Line& l = *it;
        if (l.kind != LK::MSG && l.kind != LK::ACTION) continue;
        if (!l.self) { put(l.nick, l.hilight ? 1 : 2); continue; }
        std::string w;  // "alice: hi", "thanks bob": every word of yours that could be a nick
        for (char ch : l.text + " ")
            if (isalnum((unsigned char)ch) || (ch && strchr("[]\\`_^{|}-", ch))) w += ch;
            else if (!w.empty()) put(w, 0), w.clear();
    }
    return r;
}

// ---- /web and /bnc: start, stop, restart, how it is; /bnc password ------------------------------------
void Core::serve_cmd(Buffer* b, const std::string& w, std::string args) {
    bool web = w == "web";
    std::string a = word(args), name = web ? "The webchat" : "The bouncer";
    auto info = [&](const std::string& t) { print(b, LK::INFO, t); };
    auto drop = [&](const char* why) { if (!web) for (auto& x : bncs) bnc_put(*x, std::string("ERROR :Closing link: ") + why), x->done = true; };
    if (a == "on") a = "start";
    if (a == "off") a = "stop";
    if (a == "start" || a == "stop") {
        bool want = a == "start";
        if (want == on(w, "enabled")) return info(name + " is " + (want ? "on" : "off") + " already" + (want ? ": /" + w + " restart starts it again" : ""));
        if (!want) drop("the bouncer stops");
        cfg[w]["enabled"] = want ? "on" : "off", save = true, ver++;
        if (web && web_apply) web_apply();
        if (!web && bnc_apply) bnc_apply();
        return info(name + (want ? " starts on port " + opt(w, "port") : " stops") + (want ? "" : web ? ": the console still works, /web start brings it back" : ""));
    }
    if (a == "app" && web) {  // the webchat as an app (PWA): the device must trust the board's CA first
        std::string at = board_ip.empty() ? "192.168.4.1" : board_ip, port = opt("web", "port") == "443" ? "" : ":" + opt("web", "port");
        info("\x02The webchat as an app\x02 (home screen, dock, its own window): each device trusts this board's certificate once");
        info("1. On the device, open http://" + at + "/isekur-ca.crt (it downloads the board's CA)");
        info("2. iPhone/iPad: Settings, Profile Downloaded, Install; then General, About, Certificate Trust Settings: turn it on");
        info("   Android: Settings, Security, Encryption & credentials, Install a certificate, CA certificate");
        info("   Mac: open it, Keychain Access, double-click it, Trust: Always Trust. Windows: open it, Install, Local Machine, Trusted Root");
        info("3. Open https://" + at + port + " (or https://" + board_host + port + "): no warning now. Then Share, Add to Home Screen (iOS),");
        info("   the menu's Install app (Android, Chrome, Edge) or File, Add to Dock (Safari on a Mac)");
        return info("The CA is this board's only: it signs nothing else. A new address on the Wi-Fi gets a new certificate by itself");
    }
    if (a == "restart") {
        if (!on(w, "enabled")) return print(b, LK::ERROR, name + " is off: /" + w + " start");
        drop("the bouncer restarts");
        if (serve_restart) serve_restart(w);
        return info(name + " starts again on port " + opt(w, "port"));
    }
    if (a == "password" && !web) {
        std::string p = word(args);
        if (p == "off" || p == "clear") {
            cfg["bnc"].erase("password_hash"), save = true;
            return did("The bouncer takes the board's login again (/login)");
        }
        if (!p.empty()) return print(b, LK::ERROR, "Usage: /bnc password, alone: it asks for it, hidden. /bnc password off: the board's login again");
        return ask(b, "bouncer password", [this, id = b->id](const std::string& pw) {
            Buffer* x = by_id(id) ? by_id(id) : home;
            if (pw.size() < 10 || pw.size() > 128) return print(x, LK::ERROR, "The password needs 10 to 128 characters: nothing changed");
            if (!hash_pw) return print(x, LK::ERROR, "No login here");
            run([h = hash_pw, pw] { return h(pw); }, [this](const std::string& hash) {
                cfg["bnc"]["password_hash"] = hash, save = true;
                did("Saved: IRC clients log in to the bouncer as " + opt("login", "user") + "/network:that password now; SSH and the webchat keep the board's");
            });
        });
    }
    if (!a.empty() && a != "status") return print(b, LK::ERROR, "Usage: /" + w + (web ? " [status|start|stop|restart]" : " [status|start|stop|restart|password]"));
    std::string st = serve_state ? serve_state(w) : "";
    // as iSekur's: "Webchat on <url>" or "is stopped"; the bouncer's address, how to log in, and who is on
    size_t pp = st.find("port ");
    int port = pp == std::string::npos ? atoi(opt(w, "port").c_str()) : atoi(st.c_str() + pp + 5);
    std::string ip = board_ip.empty() ? "192.168.4.1" : board_ip;
    if (!on(w, "enabled")) return info(name + " is stopped (/" + w + " start)");
    if (web) {
        size_t cm = st.find(", ");
        return info("Webchat on https://" + ip + (port == 443 ? "" : ":" + std::to_string(port)) + (cm == std::string::npos ? "" : " (" + st.substr(cm + 2) + ")"));
    }
    info("BNC on " + ip + ":" + std::to_string(port) + " (TLS), log in as " + opt("login", "user") + "/<network>:<password>" + (cfg["bnc"]["password_hash"].empty() ? "" : " (the bouncer's own password; /bnc password off: the board's login)"));
    for (auto& x : bncs) info("  " + x->ip + "  " + (x->net.empty() ? "(no network)" : x->net) + " as " + (x->on ? x->user : "logging in") + (x->passive() ? " (passive)" : ""));
    if (bncs.empty()) info("  no clients attached");
}

// ---- /theme available|install|update|remove: the community catalog (github.com/gcanosa/isekur-themes) ------------
using Entry = std::map<std::string, std::string>;
static std::map<std::string, Entry> catalog;  // name -> its index.json entry
static long long catalog_at = -1;
static std::map<std::string, std::string> catalog_newer;  // name -> sha256: the right file, yet with keys this iSekur doesn't read, so made for a newer one
static int catalog_st = 0;  // the pickers': 0 not asked yet, 1 have it, 2 it couldn't be reached
static std::map<std::string, std::string> mine() {  // the installed ones: name -> the file as it came
    std::map<std::string, std::string> m;
    std::string_view u = user_themes;
    for (size_t at = u.rfind("%%", 0) == 0 ? 0 : std::string_view::npos; at != std::string_view::npos;) {
        size_t nl = u.find('\n', at);
        if (nl == std::string_view::npos) break;
        size_t next = u.find("\n%%", nl);
        std::string_view body = u.substr(nl + 1, next == std::string_view::npos ? u.size() - nl - 2 : next - nl - 1);
        m[trim(std::string(u.substr(at + 2, nl - at - 2)))] = std::string(body);
        at = next == std::string_view::npos ? next : next + 1;
    }
    return m;
}
static void mine_put(const std::map<std::string, std::string>& m) {
    user_themes.clear();
    for (auto& [n, t] : m) user_themes += "%%" + n + "\n" + t + "\n";
}
static std::string hexs(const std::string& raw) {
    static const char* H = "0123456789abcdef";
    std::string o;
    for (unsigned char ch : raw) o += H[ch >> 4], o += H[ch & 15];
    return o;
}
static bool shipped(const std::string& n) {
    auto m = mine();
    if (m.count(n)) return false;
    auto all = theme_names();
    return std::find(all.begin(), all.end(), n) != all.end();
}
static std::map<std::string, Entry> parse_index(const std::string& j) {  // an array of flat objects
    std::map<std::string, Entry> out;
    bool str = false, esc = false;
    size_t from = std::string::npos;
    for (size_t i = 0; i < j.size(); i++) {
        char ch = j[i];
        if (str) { esc = !esc && ch == '\\'; if (ch == '"' && !esc) str = false; if (ch != '\\') esc = false; continue; }
        if (ch == '"') str = true;
        else if (ch == '{') from = i;
        else if (ch == '}' && from != std::string::npos) {
            Entry e = json_flat(j.substr(from, i - from + 1));
            if (!e["name"].empty() && e["name"].find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_-") == std::string::npos) out[e["name"]] = e;
            from = std::string::npos;
        }
    }
    return out;
}

// a key of a theme that this iSekur doesn't read, "" none; the lists are iSekur's (src/themes.cpp)
static std::string theme_unknown(const std::string& body) {
    static const std::map<std::string, std::string> KNOWN = {
        {"colors", " default topic tabbar tab_active tab_server tab_home tab_msg tab_hilight tab_data tab_quiet tab_quiet_act status status_hi status_info status_ok status_warn status_high status_crit "
                   "status_bat input input_prompt set_key set_value timestamp separator nicklist nicklist_title nicklist_border nicklist_op nicklist_voice msg_self event_marker event_marker_mid nick_bracket "
                   "nick_bracket_self marker day hilight note hilight_text hilight_line hilight_bar join join_text part part_text self_text quit notice action info event error menu menu_border menu_sel link plugin "},
        {"nicks", ""},  // any
        {"formats", " join topic topic_set created status prompt whois whowas "},
        {"layout", " nicklist_width tab_bar_width nick_width font_size frame_radius frame_gap nicklist nicklist_groups tabbar topicbar mirc_colors frame_shadow crt tab_bar_position window nick_brackets event_marker separator "
                   "timestamp font "}};
    for (auto& [sec, kv] : ini_parse(body, true)) {
        auto k = KNOWN.find(sec);
        if (k == KNOWN.end()) return "[" + sec + "]";
        if (!k->second.empty()) for (auto& [key, v] : kv) if (k->second.find(" " + key + " ") == std::string::npos) return "[" + sec + "] " + key;
    }
    return "";
}

void Core::theme_cmd(Buffer* b, std::string args) {
    std::string w = word(args), n = word(args);
    auto err = [&](const std::string& e) { print(b, LK::ERROR, e); };
    if (w.empty()) {
        std::string l, u;
        for (auto& x : theme_names()) l += " " + x;
        for (auto& [x, t] : mine()) u += " " + x;
        print(b, LK::INFO, "Theme: " + theme.name + ". There are:" + l);
        return print(b, LK::INFO, (u.empty() ? std::string("None from the catalog yet") : "From the catalog:" + u) + ". /theme available lists the catalog's, /theme install name puts one on");
    }
    if (w != "available" && w != "install" && w != "update" && w != "remove") return set(b, "general.theme " + w);
    if (w == "remove") {
        auto m = mine();
        if (n.empty() || !m.count(n)) return err(n.empty() ? "Usage: /theme remove name" : shipped(n) ? n + " comes with the firmware: it can't be removed" : "No catalog theme " + n + " here");
        m.erase(n), mine_put(m), themes_save = true;
        if (theme.name == n) set(b, "general.theme default");
        did(n + " is removed");
        if (cast) cast(web_themecat());
        return;
    }
    if (!get_file) return err("No network here to reach the catalog");
    std::string base = opt("general", "theme_url");
    if (base.rfind("https://", 0) != 0) return err("general.theme_url must start with https://");
    if (base.back() != '/') base += "/";
    if (w == "install" && (n.empty() || n.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_-") != std::string::npos)) return err("Usage: /theme install name (/theme available lists them)");
    if (w == "install" && shipped(n)) return err(n + " comes with the firmware already: /theme " + n);
    int id = b->id;
    // the file of one theme, checked against the catalog's sha256, then kept
    auto fetch_one = [this, id, base](const std::string& name, bool apply) {
        Entry e = catalog[name];
        std::string want = e["sha256"], file = e["file"].empty() ? "themes/" + name + ".theme" : e["file"];
        get_file(base + file, 64 << 10, [this, id, name, want, apply, base](bool ok, const std::string& body) {
            Buffer* x = by_id(id) ? by_id(id) : home;
            if (!ok) return print(x, LK::ERROR, name + ": the catalog couldn't be reached");
            if (hexs(sha256(body)) != want) return print(x, LK::ERROR, name + ": refused, its checksum doesn't match the catalog's");
            if (body.rfind("%%", 0) == 0 || body.find("\n%%") != std::string::npos) return print(x, LK::ERROR, name + ": refused, a line starts with %%");
            if (std::string bad = theme_unknown(body); !bad.empty()) {
                catalog_newer[name] = catalog[name]["sha256"];
                if (cast) cast(web_themecat());
                return print(x, LK::ERROR, name + " needs a newer iSekur than this one: /update, then try again (" + bad + ")");
            }
            auto m = mine();
            m[name] = body;
            size_t total = 0;
            for (auto& [k, t] : m) total += k.size() + t.size() + 4;
            // the flash has 64 KB for everything, and writes a changed blob beside the old one
            if (total > (24 << 10) && total > user_themes.size()) return print(x, LK::ERROR, name + ": no room, the catalog's themes here are up to 24 KB together (/theme remove one)");
            mine_put(m), themes_save = true;
            Theme t;
            if (!load_theme(name, t)) return print(x, LK::ERROR, name + ": not a theme iSekur can read");
            if (apply || theme.name == name) set(x, "general.theme " + name);
            did(name + (apply ? " is installed" : " is updated") + " (from " + url_host(base) + ")");
            if (cast) cast(web_themecat());
        });
    };
    auto then = [this, id, w, n, fetch_one] {
        Buffer* x = by_id(id) ? by_id(id) : home;
        if (w == "available") {
            auto m = mine();
            int k = 0;
            for (auto& [name, e] : catalog) {
                if (shipped(name)) continue;
                std::string st = !m.count(name) ? "" : hexs(sha256(m[name])) == e["sha256"] ? "  [installed]" : "  [installed, /theme update]";
                print(x, LK::INFO, name + st + (e["author"].empty() ? "" : "  by " + e["author"]) + (e["description"].empty() ? "" : ": " + e["description"]));
                k++;
            }
            return print(x, LK::INFO, k ? "/theme install name puts one on" : "The catalog has nothing that isn't here already");
        }
        if (w == "install") {
            if (!catalog.count(n)) return print(x, LK::ERROR, "The catalog has no theme " + n + ": /theme available");
            return fetch_one(n, true);
        }
        auto m = mine();  // update
        if (!n.empty() && !m.count(n)) return print(x, LK::ERROR, shipped(n) ? n + " comes with the firmware: it is updated with it (/update)" : "No catalog theme " + n + " here");
        int k = 0;
        for (auto& [name, t] : m)
            if ((n.empty() || name == n) && catalog.count(name) && hexs(sha256(t)) != catalog[name]["sha256"]) fetch_one(name, false), k++;
        if (!k) print(x, LK::INFO, m.empty() ? "No theme from the catalog here: /theme available" : n.empty() ? "Your themes are up to date with the catalog" : n + " is up to date");
    };
    if (catalog_at < 0 || (now_ms ? now_ms() : 0) - catalog_at >= 300000) print(b, LK::INFO, "Asking the catalog at " + url_host(base) + "...");
    theme_catalog([this, id, then](bool ok) {
        if (!ok) return print(by_id(id) ? by_id(id) : home, LK::ERROR, "The catalog couldn't be reached (general.theme_url)");
        then();
    });
}

static std::vector<std::function<void(bool)>> catalog_wait;  // asked while index.json is on its way
void Core::theme_catalog(std::function<void(bool)> then) {
    long long now = now_ms ? now_ms() : 0;
    if (catalog_at >= 0 && now - catalog_at < 300000) return then(true);  // raw.githubusercontent.com caches about 5 minutes anyway
    std::string base = opt("general", "theme_url");
    if (!get_file || base.rfind("https://", 0) != 0) return catalog_st = 2, then(false);
    if (base.back() != '/') base += "/";
    catalog_wait.push_back(std::move(then));
    if (catalog_wait.size() > 1) return;
    get_file(base + "index.json", 256 << 10, [this, now](bool ok, const std::string& body) {
        auto idx = ok ? parse_index(body) : std::map<std::string, Entry>{};
        if (!idx.empty()) catalog = std::move(idx), catalog_at = now;
        catalog_st = idx.empty() && catalog_at < 0 ? 2 : 1;
        auto w = std::move(catalog_wait);
        catalog_wait.clear();
        for (auto& f : w) f(catalog_at >= 0);
        ver++;  // a terminal's picker draws it
        if (cast) cast(web_themecat());
    });
}

// the pickers' list, as iSekur's: installed (and which came from the catalog, can go, have a newer version), the catalog's others
ThemeCat Core::theme_cat() const {
    ThemeCat c;
    c.st = catalog_st;
    auto have = theme_names();
    for (auto& [n, t] : mine()) {
        c.own.push_back(n);
        if (catalog.count(n) && hexs(sha256(t)) != catalog[n]["sha256"]) c.upd.push_back(n);
    }
    for (auto& [n, sha] : catalog_newer) if (catalog.count(n) && catalog[n]["sha256"] == sha) c.newer.push_back(n);  // not once there is another version
    for (auto& [n, e] : catalog) {
        c.info[n] = e;
        if (std::find(have.begin(), have.end(), n) == have.end()) c.avail.push_back(n);
    }
    return c;
}

std::string Core::web_themecat() {
    auto arr = [](const std::vector<std::string>& v) {
        std::string o = "[";
        for (auto& x : v) o += (o.size() > 1 ? "," : "") + json_str(x);
        return o + "]";
    };
    ThemeCat c = theme_cat();
    std::vector<std::string> cat;
    std::string rm, info;
    for (auto& n : c.own) rm += (rm.empty() ? "" : ",") + json_str(n) + ":" + json_str(n + ".theme in the board's flash");
    for (auto& [n, e] : c.info) {
        cat.push_back(n);
        std::string o;
        for (const char* k : {"author", "description", "github", "contact", "added"})
            if (!e[k].empty()) o += (o.empty() ? "" : ",") + json_str(k) + ":" + json_str(e[k]);
        info += (info.empty() ? "" : ",") + json_str(n) + ":{" + o + "}";
    }
    std::string base = opt("general", "theme_url");
    if (!base.empty() && base.back() != '/') base += "/";
    return "{\"t\":\"themecat\",\"themes\":" + arr(theme_names()) + ",\"mine\":" + arr(c.own) + ",\"rm\":{" + rm + "},\"avail\":" + arr(c.avail) + ",\"info\":{" + info +
           "},\"cat\":" + arr(cat) + ",\"upd\":" + arr(c.upd) + ",\"newer\":" + arr(c.newer) + ",\"shots\":" + json_str(base.rfind("https://", 0) == 0 ? base + "screenshots/" : "") +
           ",\"st\":\"" + (c.st == 1 ? "ok" : c.st == 2 ? "off" : "loading") + "\"}";
}

// ---- /fold: the webchat's arrow on a network's tab, and on the console, too -----------------------------------------------------------
void Core::fold(Buffer* st) {
    if (!st || st->type != BT::STATUS) return;
    st->collapsed = !st->collapsed, changed(st), ver++;
}

// ---- /lock ------------------------------------------------------------------------------------------------------------
using HashPw = std::function<std::string(const std::string&)>;
using CheckPw = std::function<bool(const std::string&, const std::string&)>;
static std::string lock_hash(const HashPw& hash, const CheckPw& check, const std::string& p) {  // off the lock: nothing of the Core's
    if (hash && check) return hash(p);  // the board's pair, else both here
    std::string salt = hexs(rnd_bytes(16));
    return "pbkdf2$sha256$10000$" + salt + "$" + hexs(pbkdf2_sha256(p, salt, 10000));
}
static bool lock_check(const CheckPw& check, const std::string& pass, const std::string& h) {
    if (check) return check(pass, h);
    auto p = split(h, '$');
    if (p.size() != 5 || p[4].size() != 64 || pass.size() > 256) return false;
    std::string got = hexs(pbkdf2_sha256(pass, p[3], (uint32_t)atoi(p[2].c_str())));
    unsigned char diff = got.size() != 64;
    for (size_t i = 0; i < got.size() && i < 64; i++) diff |= got[i] ^ p[4][i];
    return !diff;
}
bool Core::lock_on() const { return on("general", "lock") && !opt("general", "lock_password_hash").empty(); }

void Core::lock_try(const std::string& pass, const std::string& then, std::function<void(const std::string&)> done) {  // 3 wrong in a row wait 60 s
    long long now = now_ms ? now_ms() : 0;
    if (now < lock_wait) return done("Too many tries: wait " + std::to_string((lock_wait - now) / 1000 + 1) + "s");
    if (lock_busy) return done("Still checking the last password");  // one at a time: the count of wrong ones holds
    lock_busy = true;
    run([check = check_pw, pass, h = opt("general", "lock_password_hash")] { return std::string(lock_check(check, pass, h) ? "1" : ""); }, [this, then, done](const std::string& ok) {
        lock_busy = false;
        if (!ok.empty()) { lock_fails = 0; return done(""); }
        if (++lock_fails < 3) return done("Wrong password" + (then.empty() ? "" : ": " + then));
        lock_fails = 0, lock_wait = (now_ms ? now_ms() : 0) + 60000;
        done("Wrong password. Too many tries: wait 60s");
    });
}
std::string Core::lock_json() const {
    return std::string("{\"t\":\"lock\",\"on\":") + (locked ? "true" : "false") + ",\"bio\":false,\"msg\":" + json_str(lock_msg) + ",\"peek\":30}";
}
void Core::set_lock(bool on, bool saver) {
    locked = on, lock_msg.clear(), ver++;
    if (on) lock_anim = 'l', lock_anim_at = now_ms ? now_ms() : 0;
    if (on && saver && this->saver.empty() && this->on("screensaver", "enabled") && this->on("screensaver", "on_lock")) saver_start(opt("screensaver", "saver"));
    if (!cast) return;
    cast(lock_json());
    if (!on) for (auto& j : web_snapshot()) cast(j);  // every page gets the session again
}
void Core::unlock(const std::string& pass) {
    if (!locked || pass.empty()) return;
    poke();
    lock_try(pass, "", [this](const std::string& e) {
        if (!locked) return;
        if (e.empty()) return set_lock(false);
        lock_msg = e, ver++, lock_anim = 'f', lock_anim_at = now_ms ? now_ms() : 0;
        if (cast) cast(lock_json());
    });
}
void Core::lock_tick() {  // lock_idle minutes without a key; nobody on for 30 s
    if (locked || !lock_on() || !now_ms) return;
    long long now = now_ms(), idle = atol(opt("general", "lock_idle").c_str()) * 60000LL;
    if ((idle > 0 && key_at && now - key_at >= idle) || (!attached() && gone_at && now - gone_at > 30000)) set_lock(true);
}

// /lock: locks (no password yet: sets one, then locks); on: sets or changes it; off: stops. A change and off want the current one
void Core::lock_cmd(Buffer* b, const std::string& args) {
    if (args.empty() && lock_on()) return set_lock(true);
    int id = b->id;
    if (args.empty() || args == "on") {
        bool now = args.empty();
        auto set_new = [this, id, now] {
            Buffer* x = by_id(id) ? by_id(id) : home;
            ask(x, "new password", [this, id, now](const std::string& p1) {
                Buffer* x = by_id(id) ? by_id(id) : home;
                if (p1.size() < 4) return print(x, LK::ERROR, "At least 4 characters: /lock" + std::string(now ? "" : " on") + " to try again");
                ask(x, "password again", [this, id, now, p1](const std::string& p2) {
                    Buffer* x = by_id(id) ? by_id(id) : home;
                    if (p1 != p2) return print(x, LK::ERROR, std::string("The passwords don't match: ") + (now ? "/lock" : "/lock on") + " to try again");
                    run([h = hash_pw, k = check_pw, p1] { return lock_hash(h, k, p1); }, [this, now](const std::string& hash) {
                        cfg["general"]["lock"] = "on", cfg["general"]["lock_password_hash"] = hash, save = true;
                        did("Locking on: iSekur asks for this password at startup, on every attach and after /lock");
                        if (now) set_lock(true);
                    });
                }, true, "Lock password", {"Type it again"});
            }, true, "Lock password", {now ? "Locks the terminal and the webchat now, and at startup and on attach" : "Asked at startup, on attach and after /lock"});
        };
        if (!lock_on()) return set_new();
        return ask(b, "current password", [this, id, set_new](const std::string& p) {
            lock_try(p, "it stays as it was", [this, id, set_new](const std::string& e) {
                if (!e.empty()) return print(by_id(id) ? by_id(id) : home, LK::ERROR, e);
                set_new();
            });
        }, true, "Lock password", {"Changing it: the current one first"});
    }
    if (args == "off") {
        if (!lock_on()) return print(b, LK::INFO, "Locking is already off");
        return ask(b, "password", [this, id](const std::string& p) {
            lock_try(p, "locking stays on", [this, id](const std::string& e) {
                Buffer* x = by_id(id) ? by_id(id) : home;
                if (!e.empty()) return print(x, LK::ERROR, e);
                cfg["general"].erase("lock"), cfg["general"].erase("lock_password_hash"), save = true;
                did("Locking off");
            });
        }, true, "Lock password", {"The current one, to turn locking off"});
    }
    if (args == "status") return print(b, LK::INFO, std::string("Locking is ") + (lock_on() ? "on" : "off") + (atoi(opt("general", "lock_idle").c_str()) > 0 ? ", and after " + opt("general", "lock_idle") + " minutes without a key" : ""));
    print(b, LK::ERROR, "Usage: /lock [on|off|status]");
}

// ---- /exit and /restart: every network left; then the SSH consoles close, or the board starts again -------------------
void Core::exit_cmd(Buffer* b, const std::string& cmd, std::string args) {
    if (args == "-y" || args.rfind("-y ", 0) == 0) args = args.size() > 3 ? args.substr(3) : "";
    int id = b->id;
    auto go = [this, id, cmd, args] {
        Buffer* x = by_id(id) ? by_id(id) : home;
        for (auto& sv : servers) {
            if (sv->state != SS::DISCONNECTED) send(sv.get(), "QUIT :" + (args.empty() ? opt("general", "quit_message") : args));
            sv->want = false;  // its task sends the QUIT, then closes
        }
        if (cmd == "restart") {
            print(x, LK::INFO, "Leaving every network and restarting the board...");
            if (reboot) reboot();
            return;
        }
        exits++, ver++;
        print(x, LK::INFO, "Left every network (/connect name goes back) and closed the SSH consoles. The board stays on, the webchat and the bouncer too");
    };
    if (!lock_on()) return go();
    ask(b, "lock password", [this, id, cmd, go](const std::string& p) {
        lock_try(p, cmd == "restart" ? "the board keeps running" : "nothing was closed", [this, id, go](const std::string& e) {
            if (!e.empty()) return print(by_id(id) ? by_id(id) : home, LK::ERROR, e);
            go();
        });
    });
}

// ---- /save, /reload, /checkconf: the settings in flash -----------------------------------------------------------------
void Core::conf_cmd(Buffer* b, const std::string& cmd) {
    if (cmd == "save") return save = true, themes_save = true, did("Saved to the board's flash (changes are written as they come anyway)");
    if (cmd == "reload") {
        if (!cfg_load) return print(b, LK::ERROR, "No flash here to read");
        Ini fresh = ini_parse(cfg_load(), false);
        if (fresh.empty()) return print(b, LK::ERROR, "The settings in flash couldn't be read: nothing changed");
        cfg = fresh;
        if (!load_theme(opt("general", "theme"), theme)) load_theme("default", theme);
        setenv("TZ", tz_rule(opt("general", "timezone")).c_str(), 1), tzset();
        for (auto& f : {web_apply, ntp_apply, power_apply, bnc_apply}) if (f) f();  // each starts again only what changed
        for (auto& x : bufs) changed(x.get());
        ver++;
        if (cast) cast(web_theme()), cast(web_keys()), cast(web_cmds());
        return did("Reloaded the settings from flash. A network's own settings apply on its next /connect");
    }
    int n = 0;  // checkconf
    for (auto& [sec, kv] : cfg) {
        if (sec == "login" || sec == "keys" || sec == "alias" || sec == "wifi" || sec.rfind("store.", 0) == 0) continue;  // not settings /set changes
        bool srv = sec.rfind("server.", 0) == 0;
        for (auto& [k, v] : kv) {
            if (v.empty() || (sec == "general" && (k == "lock" || k == "lock_password_hash"))) continue;
            std::string e = value_err(srv ? "server." + sec.substr(7) : sec, k, v);
            if (e.empty() || (e == "not a setting here" && (srv || sec == "bnc"))) continue;  // a network's and the bouncer's own keep more than /set shows
            print(b, LK::ERROR, sec + "." + k + " = " + v + ": " + e), n++;
        }
    }
    print(b, LK::INFO, n ? std::to_string(n) + (n == 1 ? " problem" : " problems") + ": fix with /set (\"\" clears one)" : "No problems found in the settings");
}

// ---- the webchat's ban window: iSekur's chanops.cpp ban_list / ban_edit / ban_reply, web.cpp bans_json -----
static std::string ban_kinds(const Server* s) {
    std::string a = s->chanmodes.substr(0, s->chanmodes.find(',')), k;
    for (char m : std::string("beIq")) if (a.find(m) != std::string::npos) k += m;
    return k;
}
static bool ban_rank(const Buffer* b) {  // halfop or more may change them, an IRC operator too
    const Server* s = b->srv;
    auto me = b->nicks.find(irc_lower(s->nick));
    return (me != b->nicks.end() && me->second.prefix.find_first_of("~&@%") != std::string::npos) || s->umodes.find('o') != std::string::npos;
}
std::string Core::web_bans(Buffer* b) {  // v: [mask, set by, when, when our /tempban lifts it (0: never)]
    Server* s = b->srv;
    const auto& bl = s->bl;
    std::string o = "{\"t\":\"bans\",\"buf\":" + std::to_string(b->id) + ",\"chan\":" + json_str(bl.chan) + ",\"mode\":\"" + bl.mode + "\",\"kinds\":" + json_str(ban_kinds(s)) +
                    ",\"loading\":" + (bl.loading ? "1" : "0") + ",\"err\":" + json_str(bl.err) + ",\"can\":" + (ban_rank(b) ? "1" : "0") + ",\"now\":" + std::to_string((long long)time(nullptr)) + ",\"v\":[";
    for (size_t i = 0; i < bl.v.size(); i++) {
        long long until = 0;
        if (bl.mode == 'b')
            for (auto& t : tempbans) if (t.net == s->name && t.mask == bl.v[i].mask && irc_lower(t.chan) == irc_lower(bl.chan)) until = t.at;
        o += (i ? ",[" : "[") + json_str(bl.v[i].mask) + "," + json_str(bl.v[i].setter) + "," + std::to_string((long long)bl.v[i].ts) + "," + std::to_string(until) + "]";
    }
    return o + "]}";
}
void Core::ban_list(Buffer* b, char mode) {
    Server* s = b->srv;
    if (!s || b->type != BT::CHANNEL || !b->joined || s->state != SS::CONNECTED) return print(b, LK::ERROR, "The lists are those of a channel you are in: use it in its tab");
    std::string kinds = ban_kinds(s);
    if (kinds.find(mode) == std::string::npos) return print(b, LK::ERROR, std::string("This server has no +") + mode + " list" + (kinds.empty() ? "" : " (it has: " + kinds + ")"));
    s->bl = Server::BanList{};
    s->bl.chan = b->name, s->bl.mode = mode, s->bl.loading = true, s->bl.at = time(nullptr);
    send(s, std::string("MODE ") + b->name + " +" + mode);
    if (cast) cast(web_bans(b));
}
void Core::ban_edit(Buffer* b, char mode, bool add, const std::string& mask) {
    Server* s = b->srv;
    if (!s || b->type != BT::CHANNEL || !b->joined) return;
    if (!ban_rank(b)) return print(b, LK::ERROR, "You need to be a channel operator or halfop to change this list");
    std::string m = mask.find_first_of("!@*:") == std::string::npos ? mask + "!*@*" : mask;  // a bare nick: nick!*@*
    if (!strchr("beIq", mode) || m.empty() || m.find_first_of(" \r\n") != std::string::npos) return;
    send(s, std::string("MODE ") + b->name + (add ? " +" : " -") + mode + " " + m);
    send(s, std::string("MODE ") + b->name + " +" + mode);  // the list again, with the change in
    s->bl.err.clear(), s->bl.v.clear(), s->bl.loading = true, s->bl.at = time(nullptr);
    if (cast) cast(web_bans(b));
}
// the replies to a list the window asked for are its; a /mode +b typed by hand has nobody waiting: the generic lines show it
bool Core::ban_reply(Server* s, const Msg& m) {
    static const std::map<std::string, std::pair<char, bool>> num = {  // reply -> list mode, is it the end
        {"367", {'b', false}}, {"368", {'b', true}}, {"348", {'e', false}}, {"349", {'e', true}},
        {"346", {'I', false}}, {"347", {'I', true}}, {"728", {'q', false}}, {"729", {'q', true}}};
    auto& bl = s->bl;
    if (!bl.loading) return false;
    Buffer* b = find(s, bl.chan);
    if (!b) return false;
    if (m.cmd == "482") {  // not allowed to see it: the wait ends; the generic line shows it too
        if (irc_lower(m.p(1)) != irc_lower(bl.chan)) return false;
        bl.loading = false, bl.err = m.p(2);
        if (cast) cast(web_bans(b));
        return false;
    }
    auto it = num.find(m.cmd);
    if (it == num.end() || it->second.first != bl.mode || irc_lower(m.p(1)) != irc_lower(bl.chan)) return false;
    size_t o = bl.mode == 'q' ? 3 : 2;  // 728/729 name the mode: "me #chan q mask setter time"
    if (!it->second.second) return bl.v.push_back({m.p(o), m.p(o + 1), (time_t)atoll(m.p(o + 2).c_str())}), true;
    bl.loading = false;
    if (cast) cast(web_bans(b));
    return true;
}

// the *about tab: the banner, what it is and where to read more
void Core::about(Buffer*) {
    Buffer* b = open(nullptr, BT::QUERY, "*about");
    b->lines.clear(), b->activity = b->unread = 0, changed(b);
    about_full = about_lines(false, &about_typed);
    for (size_t i = 0; i < about_full.size(); i++) {
        bool typing = !from_web && std::find(about_typed.begin(), about_typed.end(), (int)i) != about_typed.end();
        print(b, LK::INFO, typing ? "" : about_full[i]);  // about_anim types them out
    }
    if (from_web) about_typed.clear();  // nobody types them out for a browser
    about_t0 = now_ms ? now_ms() : 0, about_first = b->lines.front().id;
    select(b);
}
