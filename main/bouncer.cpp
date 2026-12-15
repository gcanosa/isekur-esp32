// The bouncer: other IRC clients (HexChat, irssi, a phone app) attach to a network the board is on. bnc.cpp has the
// sockets and TLS; this is what they say. The login is the board's: PASS user/network:password, as ZNC's.
#include "irc.h"
#include <algorithm>

static std::string iso(time_t t) { return iso_time(t); }

void Core::bnc_put(BncClient& c, const std::string& l) {
    if (c.done) return;
    if (c.out_bytes > 256 * 1024) { c.done = true; return; }  // it doesn't read: let it go rather than fill the memory
    c.out.push_back(l), c.out_bytes += l.size();
}
void Core::bnc_relay(Server* s, const std::string& l, const std::string& time) {
    for (auto& c : bncs)
        if (c->on && c->id != bnc_from && c->net == s->name) bnc_put(*c, (c->cap_time && !time.empty() ? "@time=" + time + " " : "") + l);
}
void Core::bnc_from_server(Server* s, const std::string& raw, const Msg& m) {  // a line from the network, as the clients get it
    if (bncs.empty()) return;
    const std::string& c = m.cmd;
    if (c == "PING" || c == "PONG" || c == "CAP" || c == "AUTHENTICATE" || (c.size() == 3 && c >= "001" && c <= "005")) return;  // the board's own business
    if ((c == "PRIVMSG" || c == "NOTICE") && m.p(1).rfind("+iSE2 ", 0) == 0) return;  // message() passes it on opened
    if (c == "BATCH" || c == "TAGMSG" || c == "REDACT" || c == "MARKREAD" || c == "CHATHISTORY" || c == "BOUNCER") return;  // the clients didn't ask for these
    if (auto bt = m.tags.find("batch"); bt != m.tags.end() && s->hist.count(bt->second)) return;  // history the board asked for
    std::string l = raw[0] == '@' ? raw.substr(std::min(raw.size(), raw.find(' ') + 1)) : raw;
    auto t = m.tags.find("time");
    bnc_relay(s, l, t == m.tags.end() ? "" : t->second);
}

void Core::bnc_line(BncClient& c, const std::string& raw) {
    Msg m;
    if (c.done || !irc_parse(raw, m)) return;
    const std::string& cmd = m.cmd;
    std::string me = c.nick.empty() ? "*" : c.nick;
    if (cmd == "QUIT") { c.done = true; return; }
    if (cmd == "PING") return bnc_put(c, ":isekur PONG isekur :" + m.last());
    if (cmd == "CAP") {
        std::string sub = m.p(0);
        for (auto& ch : sub) ch = (char)toupper((unsigned char)ch);
        if (sub == "LS") c.cap_neg = !c.on, bnc_put(c, ":isekur CAP " + me + " LS :server-time");
        else if (sub == "REQ") {
            bool ok = true;
            for (auto& w : split(m.last(), ' ')) if (!w.empty() && w != "server-time") ok = false;
            if (ok) c.cap_time = true;
            bnc_put(c, ":isekur CAP " + me + (ok ? " ACK :" : " NAK :") + m.last());
        } else if (sub == "END") c.cap_neg = false;
        if (c.on || sub != "END") return;
    }
    if (!c.on) {  // registering
        if (cmd == "PASS") c.pass = m.p(0);
        else if (cmd == "NICK") c.nick = m.p(0);
        else if (cmd == "USER") c.user = m.p(0), c.got_user = true;
        if (!c.got_user || c.nick.empty() || c.cap_neg || c.want_auth) return;
        std::string p = c.pass, u = c.user;  // user/network:password, or the password alone with the user in USER
        if (size_t i = p.find(':'); i != std::string::npos) u = p.substr(0, i), p = p.substr(i + 1);
        if (size_t i = u.find('/'); i != std::string::npos) c.net = u.substr(i + 1), u = u.substr(0, i);
        if (p.empty()) {
            bnc_put(c, ":isekur 464 " + c.nick + " :A password is needed: PASS user:password, or user/network:password");
            c.done = true;
            return;
        }
        c.user = u, c.pass = p, c.want_auth = true;  // the board checks it, slowly, outside the lock: then bnc_login()
        return;
    }
    Server* s = by_name(c.net);
    if (!s || cmd == "PASS" || cmd == "USER") return;
    std::string l = raw[0] == '@' ? raw.substr(std::min(raw.size(), raw.find(' ') + 1)) : raw;
    if (cmd == "PRIVMSG" || cmd == "NOTICE") {
        std::string to = m.p(0), text = m.p(1);
        bool chan = !to.empty() && s->chantypes.find(to[0]) != std::string::npos, action = text.rfind("\1ACTION ", 0) == 0;
        Buffer* b = find(s, to);
        if (!b && !chan && bufs.size() < MAX_BUFS && to.find(',') == std::string::npos && !to.empty() && to[0] != '*') b = open(s, BT::QUERY, to);
        // a chat of ours: as if typed here (shown everywhere, encrypted if it is); else as it came
        if (b && (b->type == BT::QUERY || b->joined) && (text.empty() || text[0] != '\1' || action) && s->state == SS::CONNECTED) {
            if (action) text = text.substr(8, text.size() - 8 - (text.back() == '\1'));
            bnc_from = c.id;
            say(b, text, cmd == "NOTICE" ? LK::NOTICE : action ? LK::ACTION : LK::MSG);
            bnc_from = 0;
            return;
        }
    }
    if (s->state == SS::CONNECTED) send(s, l);
}

void Core::bnc_login(BncClient& c, bool ok) {
    c.want_auth = false;
    std::fill(c.pass.begin(), c.pass.end(), 0), c.pass.clear();
    if (!ok) {
        bnc_put(c, ":isekur 464 " + c.nick + " :Wrong user or password");
        bnc_put(c, "ERROR :Closing link: wrong login");
        c.done = true;
        return;
    }
    Server* s = c.net.empty() ? (servers.empty() ? nullptr : servers[0].get()) : by_name(c.net);
    if (!s) {
        std::string l;
        for (auto& x : servers) l += (l.empty() ? "" : ", ") + x->name;
        bnc_put(c, "ERROR :No network " + (c.net.empty() ? std::string("on the board yet") : "called " + c.net) + (l.empty() ? "" : ". Log in as user/<network>: " + l));
        c.done = true;
        return;
    }
    c.net = s->name, c.on = true;
    std::string n = s->nick.empty() ? c.nick : s->nick, net = s->network.empty() ? s->name : s->network;
    auto num = [&](const std::string& code, const std::string& rest) { bnc_put(c, ":isekur " + code + " " + n + " " + rest); };
    num("001", ":Welcome to iSekur on the ESP32: " + net + " as " + n);
    num("002", ":Your host is isekur, running iSekur " ISEKUR_VERSION);
    num("003", ":This bouncer is the board's");
    num("004", "isekur iSekur-" ISEKUR_VERSION " o o");
    num("005", "CHANTYPES=" + s->chantypes + " PREFIX=(" + s->prefix_modes + ")" + s->prefix_chars + " CHANMODES=" + s->chanmodes + " NETWORK=" + net + " CASEMAPPING=rfc1459 :are supported");
    num("422", ":No MOTD");
    if (c.nick != n) bnc_put(c, ":" + c.nick + " NICK :" + n);
    c.nick = n;
    if (s->state != SS::CONNECTED) bnc_put(c, ":isekur NOTICE " + n + " :The board isn't connected to " + s->name + " right now");
    size_t replay = std::clamp(atoi(opt("bnc", "replay").c_str()), 0, 500);
    for (auto& bp : bufs) {
        Buffer* b = bp.get();
        if (b->srv != s || b->type == BT::STATUS || (b->type == BT::CHANNEL && !b->joined) || b->name[0] == '*') continue;  // *raw is ours
        if (b->type == BT::CHANNEL) {
            bnc_put(c, ":" + n + "!isekur@isekur JOIN " + b->name);
            if (!b->topic.empty()) num("332", b->name + " :" + b->topic);
            std::string names;
            for (auto& [k, e] : b->nicks) {
                names += (names.empty() ? "" : " ") + e.prefix.substr(0, 1) + e.nick;
                if (names.size() > 400) num("353", "= " + b->name + " :" + names), names.clear();
            }
            if (!names.empty()) num("353", "= " + b->name + " :" + names);
            num("366", b->name + " :End of /NAMES list");
        }
        size_t from = b->lines.size() > replay ? b->lines.size() - replay : 0;
        for (size_t i = from; i < b->lines.size(); i++) {
            const Line& x = b->lines[i];
            if (x.kind != LK::MSG && x.kind != LK::ACTION && x.kind != LK::NOTICE) continue;
            // a query: theirs come to us, ours go to them
            std::string who = x.self ? n : x.nick, to = b->type == BT::CHANNEL || x.self ? b->name : n;
            std::string body = x.kind == LK::ACTION ? "\1ACTION " + x.text + "\1" : x.text;
            bnc_put(c, (c.cap_time ? "@time=" + iso(x.ts) + " " : "") + ":" + who + "!*@* " + (x.kind == LK::NOTICE ? "NOTICE " : "PRIVMSG ") + to + " :" + body);
        }
    }
    print(home, LK::INFO, "Bouncer: " + c.user + " attached to " + s->name + " from " + c.ip);
}
int Core::bnc_add(std::shared_ptr<BncClient> c) {
    c->id = bnc_next++;
    bncs.push_back(std::move(c));
    return bncs.back()->id;
}
void Core::bnc_drop(int id) {
    bncs.erase(std::remove_if(bncs.begin(), bncs.end(), [&](auto& c) { return c->id == id; }), bncs.end());
}
