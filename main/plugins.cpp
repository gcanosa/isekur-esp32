// iSekur's plugins that are Lua there and built in here, off until /set <name>.enabled on: autosort, awaylog, keepnick, seen, remind,
// pmguard, pasteguard and push. The same words and the same rules as the Lua ones (isekur-plugins). Everything runs under Core::mu.
#include "irc.h"
#include <algorithm>
#include <cstdlib>
#include <cstring>

struct Pl {
    // awaylog
    struct AL { time_t t; std::string srv, target, nick, text; bool chan, action; };
    std::vector<AL> log, last;
    time_t gone = 0, last_from = 0, last_to = 0;
    // keepnick: per network
    std::map<std::string, long long> asked, tried, next_at;
    std::set<std::string> paused;
    // seen
    struct Seen { time_t t; std::string nick, chan, what; };
    std::map<std::string, Seen> seen;  // "<network>\t<nick lowercased>"
    std::map<std::string, long long> answered;
    // pmguard
    struct Held { std::string nick; std::vector<std::string> lines; };
    std::map<std::string, Held> held;
    std::deque<std::string> order;
    std::set<std::string> told;
    // pasteguard: "<network>\t<tab>" -> the paste that failed to upload
    std::map<std::string, std::string> pending;
    // push
    long long minute = 0;
    int sent = 0;
    bool warned = false;
    // remind
    bool started = false;
};
static Pl& st(Core& c) {
    if (!c.pl) c.pl = std::make_shared<Pl>();
    return *c.pl;
}

static std::string ago(long s) {  // 45s, 12m, 2h13m, 3d
    if (s < 60) return std::to_string(s) + "s";
    if (s < 3600) return std::to_string(s / 60) + "m";
    long h = s / 3600, m = s % 3600 / 60;
    if (h < 48) return std::to_string(h) + "h" + (m > 0 ? std::to_string(m) + "m" : "");
    return std::to_string(h / 24) + "d";
}
static std::string plural(size_t n, const char* w) { return std::to_string(n) + " " + w + (n == 1 ? "" : "s"); }
static bool same(const std::string& a, const std::string& b) { return irc_lower(a) == irc_lower(b); }
static std::string join(const std::vector<std::string>& v, const char* sep) {
    std::string o;
    for (auto& x : v) o += (o.empty() ? "" : sep) + x;
    return o;
}
static std::string short_(const std::string& t) { return t.size() > 120 ? t.substr(0, 117) + "..." : t; }

// ---- autosort: each network's tabs together, its console first, the rest A to Z; networks keep their order, a tab you /moved stays ----
void Core::sort_tabs() {
    auto& bs = bufs;
    std::map<const Server*, size_t> first;
    for (size_t i = 0; i < bs.size(); i++)
        if (bs[i]->srv) first.emplace(bs[i]->srv, i);
    auto grp = [&](size_t i) { return bs[i]->srv ? first[bs[i]->srv] : i; };
    std::vector<size_t> ord(bs.size());
    for (size_t i = 0; i < ord.size(); i++) ord[i] = i;
    std::stable_sort(ord.begin(), ord.end(), [&](size_t x, size_t y) { return grp(x) < grp(y); });
    for (size_t s = 0, e; s < ord.size(); s = e) {  // within a network: a /moved tab keeps its place, the others fill the rest by name
        for (e = s; e < ord.size() && grp(ord[e]) == grp(ord[s]); e++) {}
        std::vector<size_t> free;
        for (size_t k = s; k < e; k++) if (!bs[ord[k]]->placed) free.push_back(ord[k]);
        auto key = [&](size_t i) { return std::make_pair(!(bs[i]->srv && bs[i].get() == bs[i]->srv->status), irc_lower(bs[i]->name)); };
        std::stable_sort(free.begin(), free.end(), [&](size_t x, size_t y) { return key(x) < key(y); });
        for (size_t k = s, f = 0; k < e; k++) if (!bs[ord[k]]->placed) ord[k] = free[f++];
    }
    if (std::is_sorted(ord.begin(), ord.end())) return;  // ord is a permutation: sorted means unchanged
    std::vector<std::unique_ptr<Buffer>> out;
    for (size_t i : ord) out.push_back(std::move(bs[i]));
    bs = std::move(out);
    ver++;
    if (cast) cast(web_order());
}

// ---- awaylog ------------------------------------------------------------------
static bool present(Core& c) {
    if (c.on("awaylog", "detached") && !c.attached()) return false;
    for (auto& s : c.servers) if (s->away) return false;
    return true;
}
static bool multinet(const std::vector<Pl::AL>& l) {
    for (auto& x : l) if (x.srv != l[0].srv) return true;
    return false;
}
static void away_show(Core& c, const std::vector<Pl::AL>& lines, time_t from, time_t to, size_t max, Buffer* at, bool named) {
    bool multi = multinet(lines);
    std::map<std::string, int> count;
    std::vector<std::pair<std::string, const Pl::AL*>> order;
    for (auto& l : lines) {
        std::string k = l.srv + "\t" + (l.chan ? l.target : l.nick);
        if (!count[k]++) order.push_back({k, &l});
    }
    std::vector<std::string> parts;
    for (auto& [k, l] : order)
        parts.push_back((l->chan ? plural(count[k], "mention") + " in " + l->target : plural(count[k], "PM") + " from " + l->nick) + (multi || named ? " on " + l->srv : ""));
    c.info_note(at, "While you were away (" + ago((long)(to - from)) + "): " + join(parts, ", "));
    size_t f = lines.size() > max ? lines.size() - max : 0;
    if (f) c.print(at, LK::INFO, "  … " + std::to_string(f) + " earlier: /awaylog");
    for (size_t i = f; i < lines.size(); i++) {
        auto& l = lines[i];
        c.print(at, LK::INFO, "  " + fmt_time(l.t, "%H:%M") + "  " + (multi ? l.srv + " " : "") + (l.chan ? l.target + " " : "") + (l.action ? "* " + l.nick + " " : "<" + l.nick + "> ") + l.text);
    }
}
static void away_tick(Core& c) {
    Pl& p = st(c);
    if (!present(c)) { if (!p.gone) p.gone = time(nullptr); return; }
    time_t from = p.gone;
    p.gone = 0;
    if (p.log.empty()) return;
    p.last = std::move(p.log), p.log.clear();
    p.last_from = from ? from : p.last[0].t, p.last_to = time(nullptr);
    std::map<std::string, std::vector<Pl::AL>> by;
    std::vector<std::string> nets;
    for (auto& l : p.last) {
        if (!by.count(l.srv)) nets.push_back(l.srv);
        by[l.srv].push_back(l);
    }
    for (auto& n : nets)
        if (Server* s = c.by_name(n)) away_show(c, by[n], p.last_from, p.last_to, (size_t)std::max(0, atoi(c.opt("awaylog", "show").c_str())), s->status, false);
    Buffer* a = c.active;
    if (a && !(nets.size() == 1 && a->srv && a->srv->name == nets[0] && a == a->srv->status))
        c.info_note(a, plural(p.last.size(), "message") + " for you while you were away, in the console of " + join(nets, ", ") + " (or /awaylog)");
}

// ---- keepnick ------------------------------------------------------------------
static std::string want_nick(Core& c, Server* s) {
    std::string n = c.opt("keepnick", "nick");
    if (n.empty()) n = c.opt("server." + s->name, "nick");
    if (n.empty()) n = c.opt("general", "nick");
    return n;
}
static bool missing(Core& c, Server* s) {
    std::string w = want_nick(c, s);
    return !w.empty() && s->state == SS::CONNECTED && !same(s->nick, w) && !st(c).paused.count(s->name) && c.on("keepnick", "enabled");
}
static void grab(Core& c, Server* s) {
    Pl& p = st(c);
    long long now = c.now_ms() / 1000;
    if (!missing(c, s) || (p.tried.count(s->name) && p.tried[s->name] + 5 > now)) return;  // at most one try every 5 s
    p.tried[s->name] = now;
    c.send(s, "NICK " + want_nick(c, s));
}
static void keep_tick(Core& c) {
    Pl& p = st(c);
    long long now = c.now_ms() / 1000;
    for (auto& s : c.servers) {
        long every = atol(c.opt("keepnick", "every").c_str());
        if (missing(c, s.get()) && every > 0 && now >= p.next_at[s->name]) {
            p.next_at[s->name] = now + every, p.asked[s->name] = now;
            c.send(s.get(), "ISON " + s->nick + " " + want_nick(c, s.get()));  // you first: tells our answer from /notify's
        }
    }
}

// ---- seen ---------------------------------------------------------------------
static void seen_put(Core& c, Server* s, const std::string& nick, const std::string& chan, const std::string& what) {
    Pl& p = st(c);
    p.seen[s->name + "\t" + irc_lower(nick)] = {time(nullptr), nick, chan, what};
    size_t max = (size_t)std::max(1, atoi(c.opt("seen", "max").c_str()));
    if (p.seen.size() <= max + max / 10) return;  // a little slack: not a full sort on every new nick
    std::vector<std::pair<time_t, std::string>> all;
    for (auto& [k, v] : p.seen) all.push_back({v.t, k});
    std::sort(all.begin(), all.end());
    for (size_t i = 0; i + max < all.size(); i++) p.seen.erase(all[i].second);
}
static std::string seen_answer(Core& c, Server* s, const std::string& nick, const std::string& from_chan) {
    Pl& p = st(c);
    if (s && same(s->nick, nick)) return "That's you";
    std::vector<std::string> here;
    if (s)
        for (auto& b : c.bufs)
            if (b->srv == s && b->type == BT::CHANNEL && b->joined && b->nicks.count(irc_lower(nick)) && (from_chan.empty() || same(b->name, from_chan))) here.push_back(b->name);
    if (!here.empty()) return nick + " is here now, in " + join(here, ", ");
    const Pl::Seen* r = nullptr;
    std::string net = s ? s->name : "", rk;
    if (s) if (auto it = p.seen.find(net + "\t" + irc_lower(nick)); it != p.seen.end()) r = &it->second, rk = it->first;
    if (!r && from_chan.empty())  // the tab's network doesn't know them: the newest on any other
        for (auto& [k, v] : p.seen)
            if (k.substr(k.find('\t') + 1) == irc_lower(nick) && (!r || v.t > r->t)) r = &v, rk = k;
    if (!r) return "I haven't seen " + nick;
    long age = (long)(time(nullptr) - r->t);
    std::string srv = rk.substr(0, rk.find('\t'));
    std::string o = r->nick + " was last seen " + ago(age) + " ago (" + fmt_time(r->t, age < 6 * 86400 ? "%a %H:%M" : "%b %d %Y") + ")";
    if (srv != net) o += " on " + srv;
    if (!from_chan.empty() && !same(r->chan, from_chan)) return o;  // elsewhere: when, not where or what
    return o + ", " + r->what;
}

// ---- remind --------------------------------------------------------------------
struct Rem { long id; time_t due; std::string srv, tab, text; };
static std::vector<Rem> reminders(Core& c) {
    std::vector<Rem> out;
    auto st_ = c.cfg.find("store.remind");
    if (st_ == c.cfg.end()) return out;
    for (auto& [k, v] : st_->second) {
        if (k.size() < 2 || k[0] != 'r' || k.find_first_not_of("0123456789", 1) != std::string::npos) continue;
        auto f = split(v, '\t');
        if (f.size() < 4) continue;
        std::string text = f[3];
        for (size_t i = 4; i < f.size(); i++) text += "\t" + f[i];
        out.push_back({atol(k.c_str() + 1), (time_t)atoll(f[0].c_str()), f[1], f[2], text});
    }
    std::sort(out.begin(), out.end(), [](const Rem& a, const Rem& b) { return a.due < b.due; });
    return out;
}
static std::string left(long s) {
    if (s < 60) return std::to_string(s) + "s";
    long d = s / 86400, h = s % 86400 / 3600, m = s % 3600 / 60;
    if (d > 0) return std::to_string(d) + "d" + (h > 0 ? std::to_string(h) + "h" : "");
    return (h > 0 ? std::to_string(h) + "h" : "") + (m > 0 ? std::to_string(m) + "m" : "");
}
static long when(const std::string& spec, time_t now) {  // "10m", "1h30m", "2d", "90s", "1w" or "18:30" (the next one): seconds from now, 0 if it isn't one
    int hh, mm;
    char end;
    if (spec.find(':') != std::string::npos) {
        if (spec.size() < 4 || spec.size() > 5 || spec[spec.size() - 3] != ':' || sscanf(spec.c_str(), "%d:%d%c", &hh, &mm, &end) != 2 || hh < 0 || hh > 23 || mm < 0 || mm > 59) return 0;
        tm l;
        localtime_r(&now, &l);
        long t = hh * 3600 + mm * 60 - (l.tm_hour * 3600 + l.tm_min * 60 + l.tm_sec);
        return t > 0 ? t : t + 86400;  // ponytail: a DST change that night moves it an hour
    }
    long total = 0;
    for (size_t i = 0; i < spec.size();) {
        size_t d = i;
        while (d < spec.size() && isdigit((unsigned char)spec[d])) d++;
        if (d == i || d - i > 7 || d >= spec.size()) return 0;
        const char* u = strchr("smhdw", spec[d]);
        if (!u || !spec[d]) return 0;
        static const long mul[] = {1, 60, 3600, 86400, 604800};
        total += atol(spec.substr(i, d - i).c_str()) * mul[u - "smhdw"];
        i = d + 1;
    }
    return total;
}
static void remind_show(Core& c, const Rem& r, bool late) {
    std::string text = "Reminder: " + r.text + (late ? " (it was due " + fmt_time(r.due, "%a %H:%M") + ")" : "");
    Server* s = r.srv.empty() ? nullptr : c.by_name(r.srv);
    Buffer* b = s ? c.find(s, r.tab) : nullptr;
    if (!b && s) b = s->status;
    if (!b) b = c.home;
    c.info_note(b, text);
    if (c.active && c.active != b) c.info_note(c.active, text);
}
static void remind_tick(Core& c) {
    Pl& p = st(c);
    time_t now = time(nullptr);
    for (auto& r : reminders(c)) {
        if (r.due > now) break;
        c.cfg["store.remind"].erase("r" + std::to_string(r.id)), c.save = true;
        remind_show(c, r, !p.started && now - r.due > 60);
    }
    p.started |= c.clock_ok;  // before the time is known nothing looks due: what is at its first tick came due while the board was off
}

// ---- pmguard ------------------------------------------------------------------
static std::vector<std::string> allowed_list(Core& c, Server* s) {
    std::string v = c.opt("server." + s->name, "pm_allowed");  // ponytail: a network's list (what /pmguard edits), else everywhere's; emptying it falls back
    if (v.empty()) v = c.opt("pmguard", "allowed");
    std::vector<std::string> l;
    for (auto& n : split(v, ' ')) if (!n.empty()) l.push_back(n);
    return l;
}
static bool is_in(const std::vector<std::string>& l, const std::string& n) {
    for (auto& x : l) if (same(x, n)) return true;
    return false;
}
static bool allowed(Core& c, Server* s, const std::string& n) { return is_in(allowed_list(c, s), n); }
static void set_allowed(Core& c, Server* s, const std::vector<std::string>& l) { c.cfg["server." + s->name]["pm_allowed"] = join(l, " "), c.save = true; }
static void allow(Core& c, Server* s, const std::string& n) {
    auto l = allowed_list(c, s);
    if (!is_in(l, n)) l.push_back(n), set_allowed(c, s, l);
}
static void deny(Core& c, Server* s, const std::string& n) {
    auto l = allowed_list(c, s);
    l.erase(std::remove_if(l.begin(), l.end(), [&](const std::string& x) { return same(x, n); }), l.end());
    set_allowed(c, s, l);
}
static void drop_held(Pl& p, const std::string& k) {
    p.held.erase(k);
    p.order.erase(std::remove(p.order.begin(), p.order.end(), k), p.order.end());
}
static bool serviceish(const std::string& n) {
    std::string l = irc_lower(n);
    return n.find_first_of(".*") != std::string::npos || (l.size() >= 4 && l.compare(l.size() - 4, 4, "serv") == 0);
}

bool Core::plug_hold(Server* s, const std::string& nick, const std::string& text, bool action) {
    if (!on("pmguard", "enabled") || serviceish(nick) || allowed(*this, s, nick)) return false;
    if (on("pmguard", "channels"))
        for (auto& b : bufs) if (b->srv == s && b->type == BT::CHANNEL && b->nicks.count(irc_lower(nick))) return false;
    Pl& p = st(*this);
    std::string k = s->name + "\t" + irc_lower(nick);
    auto it = p.held.find(k);
    if (it == p.held.end()) {
        if (p.order.size() >= 50) drop_held(p, p.order.front());
        it = p.held.emplace(k, Pl::Held{nick, {}}).first;
        p.order.push_back(k);
    }
    if (it->second.lines.size() < 20) it->second.lines.push_back(fmt_time(time(nullptr), "%H:%M") + " " + (action ? "* " + nick + " " : "<" + nick + "> ") + text);
    if (p.told.insert(k).second) {
        info_note(s->status, "Held a private message from " + nick + ": /pmguard allow " + nick + " opens it, /pmguard show " + nick + " shows it here");
        if (std::string r = opt("pmguard", "reply"); !r.empty() && r != "off") send(s, "NOTICE " + nick + " :" + r);
    }
    return true;
}

// ---- pasteguard ----------------------------------------------------------------
static bool paste_chat(const Core& c, Buffer* b) {
    return b && b->srv && (b->type == BT::CHANNEL || b->type == BT::QUERY) && b->name[0] != '*' && c.on("pasteguard", "enabled");
}
bool Core::plug_paste_on(Buffer* b) const { return paste_chat(*this, b) && http_post; }
static void paste_upload(Core& c, Buffer* b, const std::string& text) {
    Pl& p = st(c);
    std::string k = b->srv->name + "\t" + b->name;
    int id = b->id;
    size_t n = 1 + std::count(text.begin(), text.end(), '\n');
    c.http_post(c.opt("pasteguard", "service"), text + "\n", [&c, k, id, text, n](int status, const std::string& body) {
        Buffer* b = c.by_id(id);
        if (!b) return;
        std::string url = trim(body);
        bool good = (status == 200 || status == 201 || status == 206) && url.rfind("http", 0) == 0 && url.find_first_of(" \t\r\n") == std::string::npos;
        if (good) {
            st(c).pending.erase(k);
            c.say(b, url + " (" + std::to_string(n) + " lines)", LK::MSG);
            if (status == 206) c.info_note(b, "The paste was too long for the pastebin: it has only the start");
        } else {
            st(c).pending[k] = text;
            c.info_note(b, "The paste didn't upload (" + (status ? "HTTP " + std::to_string(status) : std::string("no answer")) + "), nothing was sent: /pasteguard send sends its " + std::to_string(n) + " lines, /pasteguard retry tries again");
        }
    });
    (void)p;
}
bool Core::plug_paste(Buffer* b, const std::vector<std::string>& ls) {
    if (!plug_paste_on(b) || ls.size() < 2 || (long)ls.size() < atol(opt("pasteguard", "lines").c_str())) return false;
    if (b->srv->state != SS::CONNECTED || (b->type == BT::CHANNEL && !b->joined)) return false;  // the usual error says why
    std::string text;
    for (auto& l : ls) {
        if (l[0] == '/' && l.rfind("//", 0) != 0) return false;  // commands in it: not a paste of chat
        text += (text.empty() ? "" : "\n") + (l[0] == '/' ? l.substr(1) : l);
    }
    paste_upload(*this, b, text);
    return true;
}

// ---- push ----------------------------------------------------------------------
static std::string enc(const std::string& s) {
    std::string o;
    for (unsigned char ch : s) {
        char b[4];
        if (isalnum(ch) || strchr("-._~", ch)) o += (char)ch;
        else snprintf(b, sizeof b, "%%%02X", ch), o += b;
    }
    return o;
}
static std::string push_url(Core& c, const std::string& title, const std::string& text, std::string& why) {
    if (c.opt("push", "service") == "telegram") {
        std::string tok = c.opt("push", "token"), chat = c.opt("push", "chat");
        if (tok.empty() || chat.empty()) return why = "set token and chat: /plugin set push token ...", "";
        return "https://api.telegram.org/bot" + tok + "/sendMessage?chat_id=" + enc(chat) + "&text=" + enc(title + "\n" + text);
    }
    std::string topic = c.opt("push", "topic"), server = c.opt("push", "server");
    if (topic.empty()) return why = "set a topic: /plugin set push topic <something hard to guess>", "";
    while (!server.empty() && server.back() == '/') server.pop_back();
    return server + "/" + enc(topic) + "/publish?title=" + enc(title) + "&message=" + enc(text) + "&tags=speech_balloon";  // ponytail: ntfy's GET publish; fine for IRC-sized lines
}
static std::string push_send(Core& c, const std::string& title, const std::string& text, int tell) {  // tell: a buffer id to say a failure in, else once per streak; "": the reason it can't
    std::string why, u = push_url(c, title, text, why);
    if (u.empty()) return why;
    if (!c.get_file) return "no network here";
    c.get_file(u, 4096, [&c, tell](bool ok, const std::string&) {
        Pl& p = st(c);
        if (ok) { p.warned = false; return; }
        if (!p.warned || tell) {
            Buffer* b = tell ? c.by_id(tell) : c.home;
            c.info_note(b ? b : c.home, "push failed: no answer (https only: check the service, topic, token and chat)");
        }
        p.warned = true;
    });
    return "";
}

// ---- hooks ----------------------------------------------------------------------
void Core::plug_tick() {
    if (on("autosort", "enabled")) sort_tabs();
    if (on("awaylog", "enabled")) away_tick(*this);
    if (on("keepnick", "enabled")) keep_tick(*this);
    if (on("remind", "enabled")) remind_tick(*this);
}

void Core::plug_connect(Server* s) {
    Pl& p = st(*this);
    p.paused.erase(s->name), p.tried.erase(s->name), p.next_at.erase(s->name), p.asked.erase(s->name);
}

bool Core::plug_line(Server* s, const Msg& m) {
    const std::string& c = m.cmd;
    Pl& p = st(*this);
    long long now = now_ms() / 1000;
    if (on("keepnick", "enabled")) {
        auto a = p.asked.find(s->name);
        if (c == "303" && a != p.asked.end() && a->second + 30 > now) {
            auto on_ = split(m.last(), ' ');
            on_.erase(std::remove(on_.begin(), on_.end(), std::string()), on_.end());
            if (on_.empty() || !same(on_[0], s->nick)) return false;  // not ours: /notify's ISON
            p.asked.erase(a);
            bool taken = false;
            for (auto& n : on_) taken |= same(n, want_nick(*this, s));
            if (!taken) grab(*this, s);
            return true;
        }
        if ((c == "433" || c == "437" || c == "438") && p.tried.count(s->name) && p.tried[s->name] + 10 > now) return true;  // what the server says to our NICK
    }
    if (m.prefix.find('!') == std::string::npos || hist_into) return false;  // not a server's, not a replay's
    bool me = same(m.nick, s->nick);
    if (on("keepnick", "enabled") && (c == "QUIT" || c == "NICK")) {
        if (c == "NICK" && me) {
            if (same(m.p(0), want_nick(*this, s))) info_note(s->status, "You have your nick back: " + m.p(0)), p.tried.erase(s->name);
        } else if (!me && same(m.nick, want_nick(*this, s))) grab(*this, s);
    }
    if (on("pmguard", "enabled") && c == "NICK" && allowed(*this, s, m.nick)) allow(*this, s, m.p(0));
    if (on("seen", "enabled") && !hist_into) {
        auto why = [&](size_t i) { return m.p(i).empty() ? "" : " (" + short_(m.p(i)) + ")"; };
        if (c == "JOIN" && !me) seen_put(*this, s, m.nick, m.p(0), "joining " + m.p(0));
        else if (c == "PART" && !me) seen_put(*this, s, m.nick, m.p(0), "leaving " + m.p(0) + why(1));
        else if (c == "KICK" && !same(m.p(1), s->nick)) seen_put(*this, s, m.p(1), m.p(0), "being kicked from " + m.p(0) + " by " + m.nick + why(2));
        else if (c == "QUIT" && !me) seen_put(*this, s, m.nick, "", "quitting" + why(0));
        else if (c == "NICK" && !me) seen_put(*this, s, m.nick, "", "changing nick to " + m.p(0)), seen_put(*this, s, m.p(0), "", "changing nick from " + m.nick);
    }
    return false;
}

void Core::plug_msg(Server* s, Buffer* b, const Msg& m, const std::string& text, LK k, bool chan, bool hil) {
    if (hist_into || m.nick.empty() || same(m.nick, s->nick)) return;
    Pl& p = st(*this);
    bool action = k == LK::ACTION, notice = k == LK::NOTICE;
    if (on("seen", "enabled") && chan && !notice) {
        std::string q = trim(text);
        if (q.rfind("!seen ", 0) == 0 && on("seen", "reply")) {
            std::string rest = q.substr(6), who = word(rest), key = s->name + "\t" + irc_lower(b->name);
            long long now = now_ms() / 1000;
            if (!who.empty() && p.answered[key] + 10 <= now) p.answered[key] = now, say(b, seen_answer(*this, s, who, b->name), LK::MSG);
        }
        seen_put(*this, s, m.nick, b->name, (action ? "doing: * " + m.nick + " " : "saying: ") + short_(text) + " in " + b->name);
    }
    if (!hil || notice) return;
    if (on("awaylog", "enabled") && !present(*this)) {
        p.log.push_back({time(nullptr), s->name, b->name, m.nick, text, chan, action});
        size_t keep = (size_t)std::max(1, atoi(opt("awaylog", "keep").c_str()));
        while (p.log.size() > keep) p.log.erase(p.log.begin());
    }
    if (on("push", "enabled") && (chan || on("push", "pms")) && (on("push", "always") || !attached() || s->away)) {
        long long minute = time(nullptr) / 60;
        if (minute != p.minute) p.minute = minute, p.sent = 0;
        if (++p.sent > atoi(opt("push", "max").c_str())) return;
        push_send(*this, chan ? m.nick + " in " + b->name + " (" + s->name + ")" : m.nick + " (" + s->name + ")", (action ? "* " + m.nick + " " : "") + mirc_strip(text), 0);
    }
}

// ---- the commands ------------------------------------------------------------
bool Core::plug_command(Buffer* b, const std::string& cmd, std::string args) {
    Server* s = b->srv;
    Pl& p = st(*this);
    auto err = [&](const std::string& e) { print(b, LK::ERROR, e); return true; };
    auto note = [&](const std::string& e) { print(b, LK::INFO, e); return true; };
    if (cmd == "nick") {  // keepnick: a /nick of yours stops it on this network
        if (s && on("keepnick", "enabled")) {
            std::string a = args, to = word(a);
            if (!to.empty() && !same(to, want_nick(*this, s))) p.paused.insert(s->name);
            else p.paused.erase(s->name);
        }
        return false;
    }
    if ((cmd == "msg" || cmd == "query") && s && s->state == SS::CONNECTED && on("pmguard", "enabled")) {  // you write first: they're let through
        std::string a = args, to = word(a);
        if (!to.empty() && to[0] != '-' && s->chantypes.find(to[0]) == std::string::npos && to.find(',') == std::string::npos && !serviceish(to) && !allowed(*this, s, to)) {
            allow(*this, s, to);
            command(b, cmd, args);  // now it goes through; the note lands after it, in the query /query opened
            Buffer* at = cmd == "msg" ? b : find(s, to);
            print(at ? at : b, LK::INFO, "You started this conversation, so " + to + " can reply: pmguard lets their private messages through (/pmguard deny " + to + " undoes it)");
            return true;
        }
        return false;
    }
    static const std::set<std::string> OWN = {"awaylog", "seen", "remind", "pmguard", "pasteguard", "push"};
    if (!OWN.count(cmd)) return false;
    if (!on(cmd, "enabled")) return err("/" + cmd + " is the " + cmd + " plugin: /plugin enable " + cmd);
    args = trim(args);
    if (cmd == "awaylog") {
        if (args == "clear") return p.last.clear(), note("awaylog: forgotten");
        if (!args.empty()) return err("Usage: /awaylog [clear]");
        if (!p.log.empty()) return away_show(*this, p.log, p.gone ? p.gone : p.log[0].t, time(nullptr), p.log.size(), b, true), true;  // still away: what came so far
        if (p.last.empty()) return note("awaylog: nothing came while you were away");
        return away_show(*this, p.last, p.last_from, p.last_to, p.last.size(), b, true), true;
    }
    if (cmd == "seen") {
        std::string a = args, who = word(a);
        if (who.empty()) return err("Usage: /seen nick");
        return note(seen_answer(*this, s, who, ""));
    }
    if (cmd == "remind") {
        time_t now = time(nullptr);
        auto list = reminders(*this);
        if (args.empty()) {
            if (list.empty()) return note("No reminders. /remind 10m text, /remind 18:30 text");
            for (size_t i = 0; i < list.size(); i++)
                print(b, LK::INFO, std::to_string(i + 1) + ". in " + left(std::max<long>(0, (long)(list[i].due - now))) + " (" + fmt_time(list[i].due, "%a %H:%M") + ") in " + (list[i].srv.empty() ? "" : list[i].srv + "/") + list[i].tab + ": " + list[i].text);
            return true;
        }
        std::string a = args, w = word(a);
        if (w == "del" && !a.empty() && a.find_first_not_of("0123456789") == std::string::npos) {
            size_t n = (size_t)atol(a.c_str());
            if (n < 1 || n > list.size()) return err("No reminder " + a + ": /remind lists them");
            cfg["store.remind"].erase("r" + std::to_string(list[n - 1].id)), save = true;
            return note("Removed: " + list[n - 1].text);
        }
        std::string spec = irc_lower(w), text = trim(a);
        long secs = when(spec, now);
        if (!secs || text.empty()) return err("Usage: /remind 10m text, /remind 1h30m text, /remind 18:30 text, /remind del n");
        auto& store = cfg["store.remind"];
        long id = store.count("next") ? atol(store["next"].c_str()) : 1;
        store["next"] = std::to_string(id + 1);
        store["r" + std::to_string(id)] = std::to_string((long long)now + secs) + "\t" + (s ? s->name : "") + "\t" + b->name + "\t" + text, save = true;
        return note("I'll remind you in " + left(secs) + " (" + fmt_time(now + secs, "%a %H:%M") + ")");
    }
    if (cmd == "pmguard") {
        if (!s) return err("Use /pmguard in a network's tab");
        std::string a = args, what = word(a), nick = word(a);
        std::string k = nick.empty() ? "" : s->name + "\t" + irc_lower(nick);
        auto h = k.empty() ? p.held.end() : p.held.find(k);
        if (what.empty()) {
            int n = 0;
            for (auto& o : p.order)
                if (o.compare(0, s->name.size() + 1, s->name + "\t") == 0) {
                    auto& x = p.held[o];
                    n++, print(b, LK::INFO, x.nick + ": " + std::to_string(x.lines.size()) + " held, the first " + x.lines[0]);
                }
            if (!n) note("Nobody held on " + s->name + ". /pmguard allowed lists who's let through");
        } else if (what == "allowed") {
            auto l = allowed_list(*this, s);
            std::sort(l.begin(), l.end(), [](const std::string& x, const std::string& y) { return irc_lower(x) < irc_lower(y); });
            note((l.empty() ? "Nobody let through on " + s->name + " yet" : "Let through on " + s->name + ": " + join(l, " ")) + " (/plugin, pmguard's allowed, edits it)");
        } else if (what == "allow" && !nick.empty()) {
            allow(*this, s, h != p.held.end() ? h->second.nick : nick);
            if (h != p.held.end()) {
                std::string who = h->second.nick;
                auto lines = h->second.lines;
                command(b, "query", who);
                if (Buffer* q = find(s, who)) for (auto& l : lines) print(q, LK::INFO, l);
                drop_held(p, k);
            } else note(nick + " is let through from now on");
        } else if (what == "show" && !nick.empty()) {
            if (h == p.held.end()) return err("Nothing held from " + nick);
            for (auto& l : h->second.lines) print(b, LK::INFO, l);
        } else if ((what == "deny" || what == "drop") && !nick.empty()) {
            if (what == "deny") deny(*this, s, nick);
            drop_held(p, k);
            note(what == "deny" ? nick + " is held again from now on" : "Dropped what " + nick + " said");
        } else err("Usage: /pmguard, /pmguard allow|show|drop|deny nick, /pmguard allowed");
        return true;
    }
    if (cmd == "pasteguard") {
        std::string k = (s ? s->name : "") + "\t" + b->name;
        auto it = p.pending.find(k);
        if (it == p.pending.end()) return err("No paste waiting in this tab");
        std::string text = it->second;
        if (args == "retry") return paste_upload(*this, b, text), true;
        if (args != "send") return err("Usage: /pasteguard send (the lines as they are) or /pasteguard retry");
        p.pending.erase(it);
        for (auto& l : split(text, '\n')) say(b, l, LK::MSG);
        return true;
    }
    // push
    if (args != "test") return err("Usage: /push test");
    if (std::string why = push_send(*this, "iSekur", "push works", b->id); !why.empty()) return err(why);
    return note("push: test sent");
}

void Core::plug_panel(const std::string& n, Panel& pn) {
    Pl& p = st(*this);
    if (n == "awaylog") {
        if (!p.log.empty()) pn.lines.push_back("Away: " + plural(p.log.size(), "message") + " kept so far");
        else if (!p.last.empty()) pn.lines.push_back("Last time: " + plural(p.last.size(), "message") + ", /awaylog shows them");
    } else if (n == "seen") pn.lines.push_back(plural(p.seen.size(), "nick") + " remembered");
    else if (n == "remind") {
        auto l = reminders(*this);
        time_t now = time(nullptr);
        for (size_t i = 0; i < l.size() && i < 5; i++) pn.lines.push_back("in " + left(std::max<long>(0, (long)(l[i].due - now))) + ": " + l[i].text);
        if (l.empty()) pn.lines.push_back("No reminders: /remind 10m text");
    } else if (n == "pmguard") {
        for (auto& o : p.order) pn.lines.push_back(o.substr(0, o.find('\t')) + ": " + p.held[o].nick + " (" + std::to_string(p.held[o].lines.size()) + " held)");
        for (auto& s : servers) if (auto l = allowed_list(*this, s.get()); !l.empty()) pn.lines.push_back("Let through on " + s->name + ": " + join(l, " "));
    } else if (n == "keepnick") {
        for (auto& s : servers) if (on("keepnick", "enabled") && missing(*this, s.get())) pn.lines.push_back(s->name + ": on " + s->nick + ", waiting for " + want_nick(*this, s.get()));
    } else if (n == "push") {
        std::string w;
        push_url(*this, "", "", w);
        if (!w.empty()) pn.lines.push_back(w);
        pn.actions = {{"Send a test", "test"}};
    } else if (n == "pasteguard") {
        for (auto& [k, v] : p.pending) pn.lines.push_back("Waiting in " + k.substr(0, k.find('\t')) + "/" + k.substr(k.find('\t') + 1) + ": " + plural(1 + std::count(v.begin(), v.end(), '\n'), "line"));
    }
}
