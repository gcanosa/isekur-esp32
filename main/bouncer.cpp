// The bouncer: other IRC clients (HexChat, irssi, a phone app) attach to a network the board is on. bnc.cpp has the
// sockets and TLS; this is what they say. The login is the board's: PASS user/network:password, as ZNC's.
#include "irc.h"
#include <algorithm>

static std::string iso(time_t t) { return iso_time(t); }

void Core::bnc_put(BncClient& c, const std::string& l) {
    if (c.done) return;
    if (c.out_bytes > c.room) { c.done = true; return; }  // it doesn't read: let it go rather than fill the memory
    c.out.push_back(l), c.out_bytes += l.size();
}
void Core::bnc_relay(Server* s, const std::string& l, const std::string& time, const char* need) {
    for (auto& c : bncs)
        if (c->on && c->net == s->name && (c->id != bnc_from || c->caps.count("echo-message")) && (!need || c->caps.count(need)))
            bnc_put(*c, (c->cap_time && !time.empty() ? "@time=" + time + " " : "") + l);
}
void Core::bnc_from_server(Server* s, const std::string& raw, const Msg& m) {  // a line from the network, as the clients get it
    if (bncs.empty()) return;
    const std::string& c = m.cmd;
    if (c == "PING" || c == "PONG" || c == "CAP" || c == "AUTHENTICATE" || (c.size() == 3 && c >= "001" && c <= "005")) return;  // the board's own business
    if ((c == "PRIVMSG" || c == "NOTICE") && m.p(1).rfind("+iSE2 ", 0) == 0) return;  // message() passes it on opened
    if (c == "BATCH" || c == "ACK" || c == "TAGMSG" || c == "REDACT" || c == "MARKREAD" || c == "CHATHISTORY" || c == "BOUNCER" ||
        c == "METADATA" || c == "761" || c == "766" || c == "770" || c == "774") return;  // the clients didn't ask for these
    if (auto bt = m.tags.find("batch"); bt != m.tags.end() && s->hist.count(bt->second)) return;  // history the board asked for
    if (keep_refused(s, m)) return;  // keep_nick's own try
    if (on("bnc", "ignore") && ignore_drops(s, m)) return;  // whoever you /ignore, the clients don't hear either. Not -j's joins and parts: their nick lists need them
    std::string l = raw[0] == '@' ? raw.substr(std::min(raw.size(), raw.find(' ') + 1)) : raw;
    auto t = m.tags.find("time");
    std::string tm = t == m.tags.end() ? "" : t->second;
    // each client gets these as it asked for them: JOIN with the account and real name (extended-join), NAMES with user@host (userhost-in-names) and every prefix (multi-prefix)
    auto each = [&](const std::function<std::string(const BncClient&)>& as) {
        for (auto& cl : bncs)
            if (cl->on && cl->net == s->name) bnc_put(*cl, (cl->cap_time && !tm.empty() ? "@time=" + tm + " " : "") + as(*cl));
    };
    if (c == "JOIN") {
        bool ext = s->caps.count("extended-join") && m.params.size() >= 3;
        each([&](const BncClient& cl) { return ":" + m.prefix + " JOIN " + m.p(0) + (cl.caps.count("extended-join") ? " " + (ext ? m.p(1) : std::string("*")) + " :" + (ext ? m.p(2) : "") : ""); });
        return;
    }
    if (c == "353" && m.params.size() >= 4) {
        each([&](const BncClient& cl) {
            std::string ns;
            for (auto& w : split(m.last(), ' ')) {
                size_t k = std::min(w.find_first_not_of(s->prefix_chars), w.size());
                std::string nick = w.substr(k), pre = w.substr(0, k);
                if (size_t bang = nick.find('!'); bang != std::string::npos && !cl.caps.count("userhost-in-names")) nick.erase(bang);
                if (!cl.caps.count("multi-prefix")) pre = pre.substr(0, 1);
                ns += (ns.empty() ? "" : " ") + pre + nick;
            }
            return ":" + m.prefix + " 353 " + m.p(0) + " " + m.p(1) + " " + m.p(2) + " :" + ns;
        });
        return;
    }
    if (c == "INVITE" && irc_lower(m.p(0)) != irc_lower(s->nick)) {  // invite-notify: someone else's
        bnc_relay(s, l, tm, "invite-notify");
        return;
    }
    // the clients get these only if they asked for them: a client that didn't can't read them
    const char* need = c == "AWAY" ? "away-notify" : c == "ACCOUNT" ? "account-notify" : c == "CHGHOST" ? "chghost" : c == "SETNAME" ? "setname" : nullptr;
    bnc_relay(s, l, tm, need);
}

// a line of a tab as IRC, the way the client would have got it: in a private chat theirs come to us, ours go to them
static std::string as_irc(const Buffer* b, const Line& x, const std::string& n, const std::string& tags) {
    std::string who = x.self ? n : x.nick, to = b->type == BT::CHANNEL || x.self ? b->name : n;
    std::string body = x.kind == LK::ACTION ? "\1ACTION " + x.text + "\1" : x.text;
    return (tags.empty() ? "" : "@" + tags + " ") + ":" + who + "!*@* " + (x.kind == LK::NOTICE ? "NOTICE " : "PRIVMSG ") + to + " :" + body;
}
static bool talk_line(const Line& x) { return (x.kind == LK::MSG || x.kind == LK::ACTION || x.kind == LK::NOTICE) && x.more().whisper.empty(); }  // whisper: a client would take it for the channel's

// CHATHISTORY from a client: LATEST, BEFORE, AFTER, BETWEEN, AROUND, TARGETS, from the board's own tabs
static void history(Core& core, BncClient& c, Server* s, const Msg& m) {
    std::string sub = m.p(0), n = c.nick;
    for (auto& ch : sub) ch = (char)toupper((unsigned char)ch);
    int max = std::clamp(atoi(core.opt("bnc", "replay").c_str()), 1, 500);
    static int next = 1;
    std::string id = "h" + std::to_string(next++);
    bool batch = c.caps.count("batch");
    auto open = [&](const std::string& type, const std::string& target) { if (batch) core.bnc_put(c, ":isekur BATCH +" + id + " " + type + (target.empty() ? "" : " " + target)); };
    auto close = [&] { if (batch) core.bnc_put(c, ":isekur BATCH -" + id); };
    auto when = [&](const std::string& ref, Buffer* b) -> time_t {  // timestamp=..., msgid=..., * (0)
        if (ref.rfind("timestamp=", 0) == 0) return parse_server_time(ref.substr(10));
        if (ref.rfind("msgid=", 0) == 0 && b) if (Line* l = core.by_msgid(b, ref.substr(6))) return l->ts;
        return 0;
    };
    if (sub == "TARGETS") {
        time_t a = when(m.p(1), nullptr), z = when(m.p(2), nullptr);
        if (a > z) std::swap(a, z);
        open("draft/chathistory-targets", "");
        int left = std::clamp(atoi(m.p(3).c_str()), 1, max);
        for (auto& bp : core.bufs) {
            Buffer* b = bp.get();
            if (b->srv != s || b->type == BT::STATUS || b->name[0] == '*' || left <= 0) continue;
            for (auto it = b->lines.rbegin(); it != b->lines.rend(); ++it)
                if (talk_line(*it) && it->ts >= a && it->ts <= z) { core.bnc_put(c, std::string(batch ? "@batch=" + id + " " : "") + ":isekur CHATHISTORY TARGETS " + b->name + " " + iso_time(it->ts)), left--; break; }
        }
        return close();
    }
    std::string target = m.p(1);
    Buffer* b = core.find(s, target);
    std::vector<const Line*> L;
    if (b) for (auto& x : b->lines) if (talk_line(x)) L.push_back(&x);
    size_t lim = (size_t)std::clamp(atoi(m.last().c_str()), 1, max);
    std::vector<const Line*> out;
    if (sub == "LATEST") {  // the newest, after the reference if there is one
        time_t a = when(m.p(2), b);
        for (auto it = L.rbegin(); it != L.rend() && out.size() < lim; ++it) if ((*it)->ts > a || !a) out.insert(out.begin(), *it);
    } else if (sub == "BEFORE") {
        time_t z = when(m.p(2), b);
        for (auto it = L.rbegin(); it != L.rend() && out.size() < lim; ++it) if ((*it)->ts < z) out.insert(out.begin(), *it);
    } else if (sub == "AFTER") {
        time_t a = when(m.p(2), b);
        for (auto* x : L) if (x->ts > a && out.size() < lim) out.push_back(x);
    } else if (sub == "BETWEEN") {
        time_t a = when(m.p(2), b), z = when(m.p(3), b);
        bool down = a > z;
        if (down) std::swap(a, z);
        for (auto* x : L) if (x->ts > a && x->ts < z) out.push_back(x);
        if (out.size() > lim) out.erase(down ? out.begin() : out.begin() + lim, down ? out.end() - lim : out.end());
    } else if (sub == "AROUND") {
        time_t t = when(m.p(2), b);
        size_t i = 0;
        while (i < L.size() && L[i]->ts < t) i++;
        size_t from = i > lim / 2 ? i - lim / 2 : 0;
        for (size_t k = from; k < L.size() && out.size() < lim; k++) out.push_back(L[k]);
    } else return core.bnc_put(c, "FAIL CHATHISTORY INVALID_PARAMS " + sub + " :Unknown subcommand");
    open("chathistory", target);
    for (auto* x : out) core.bnc_put(c, as_irc(b, *x, n, (batch ? "batch=" + id + ";" : std::string()) + "time=" + iso_time(x->ts) + (x->msgid.empty() ? "" : ";msgid=" + escape_tag(x->msgid))));
    close();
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
        static const std::set<std::string> OFFER = {"server-time", "sasl", "echo-message", "batch", "draft/chathistory", "away-notify", "account-notify", "chghost", "setname", "multi-prefix", "extended-join", "userhost-in-names", "invite-notify", "causal.agency/passive"};
        if (sub == "LS") c.cap_neg = !c.on, bnc_put(c, ":isekur CAP " + me + " LS :server-time sasl=PLAIN echo-message batch draft/chathistory away-notify account-notify chghost setname multi-prefix extended-join userhost-in-names invite-notify causal.agency/passive");
        else if (sub == "LIST") {
            std::string l;
            for (auto& x : c.caps) l += (l.empty() ? "" : " ") + x;
            bnc_put(c, ":isekur CAP " + me + " LIST :" + l);
        } else if (sub == "REQ") {
            bool ok = true;
            for (auto& w : split(m.last(), ' ')) if (!w.empty() && !OFFER.count(w[0] == '-' ? w.substr(1) : w)) ok = false;
            for (auto& w : split(m.last(), ' ')) {
                if (!ok || w.empty()) continue;
                if (w[0] == '-') c.caps.erase(w.substr(1));
                else c.caps.insert(w);
            }
            c.cap_time = c.caps.count("server-time");
            bnc_put(c, ":isekur CAP " + me + (ok ? " ACK :" : " NAK :") + m.last());
        } else if (sub == "END") c.cap_neg = false;
        if (c.on || sub != "END") return;
    }
    if (!c.on) {  // registering
        if (cmd == "AUTHENTICATE") {
            if (!c.caps.count("sasl") || c.want_auth || c.authed) return bnc_put(c, ":isekur 907 " + me + " :You have already authenticated");
            if (!c.sasl) {
                if (m.p(0) != "PLAIN") return bnc_put(c, ":isekur 908 " + me + " PLAIN :are available"), bnc_put(c, ":isekur 904 " + me + " :SASL failed");
                return c.sasl = true, bnc_put(c, "AUTHENTICATE +");
            }
            if (m.p(0) == "*") return c.sasl = false, bnc_put(c, ":isekur 906 " + me + " :SASL aborted");
            std::string d = unb64(m.p(0));  // ponytail: one AUTHENTICATE line (up to 400 bytes) is plenty for user/net and a password
            size_t a = d.find('\0'), z = a == std::string::npos ? a : d.find('\0', a + 1);
            if (z == std::string::npos) return c.sasl = false, bnc_put(c, ":isekur 904 " + me + " :SASL failed");
            c.user = d.substr(a + 1, z - a - 1), c.pass = d.substr(z + 1), c.net.clear();
            if (size_t i = c.user.find('/'); i != std::string::npos) c.net = c.user.substr(i + 1), c.user = c.user.substr(0, i);
            std::fill(d.begin(), d.end(), 0);
            c.want_auth = true;  // checked outside the lock, then bnc_login()
            return;
        }
        if (cmd == "PASS") c.pass = m.p(0);
        else if (cmd == "NICK") c.nick = m.p(0);
        else if (cmd == "USER") c.user = m.p(0), c.got_user = true;
        if (!c.got_user || c.nick.empty() || c.cap_neg || c.want_auth) return;
        if (c.authed) return bnc_login(c, true);  // by SASL: in now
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
    if (!s || cmd == "PASS" || cmd == "USER" || cmd == "AUTHENTICATE") return;
    if (cmd == "CHATHISTORY") return history(*this, c, s, m);
    std::string l = raw[0] == '@' ? raw.substr(std::min(raw.size(), raw.find(' ') + 1)) : raw;
    if (cmd == "PRIVMSG" || cmd == "NOTICE") {
        std::string to = m.p(0), text = m.p(1);
        bool chan = !to.empty() && s->chantypes.find(to[0]) != std::string::npos, action = text.rfind("\1ACTION ", 0) == 0;
        Buffer* b = find(s, to);
        if (!b && !chan && bufs.size() < MAX_BUFS && to.find(',') == std::string::npos && !to.empty() && to[0] != '*') b = open(s, BT::QUERY, to);
        // you wrote (not a CTCP reply the client sends by itself): autoaway, as iSekur's
        if (!c.passive() && (text.empty() || text[0] != '\1' || action)) spoke = true, key_at = moved_at = now_ms();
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
    if (c.sasl && !c.authed) {  // the answer to AUTHENTICATE: registration goes on
        c.sasl = false;
        std::string me = c.nick.empty() ? "*" : c.nick;
        if (!ok) {
            bnc_put(c, ":isekur 904 " + me + " :Wrong user or password");
            if (++c.fails >= 3) bnc_put(c, "ERROR :Closing link: wrong login"), c.done = true;
            return;
        }
        c.authed = true;
        bnc_put(c, ":isekur 900 " + me + " " + me + "!" + c.user + "@isekur " + c.user + " :You are now logged in as " + c.user);
        bnc_put(c, ":isekur 903 " + me + " :SASL authentication successful");
        if (!c.got_user || c.nick.empty() || c.cap_neg) return;  // the welcome comes when registration is done
    }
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
    c.room = SIZE_MAX;  // the welcome is made at once, before its task can send any of it: every name list, and the replay cut to fit
    std::string n = s->nick.empty() ? c.nick : s->nick, net = s->network.empty() ? s->name : s->network;
    auto num = [&](const std::string& code, const std::string& rest) { bnc_put(c, ":isekur " + code + " " + n + " " + rest); };
    num("001", ":Welcome to iSekur on the ESP32: " + net + " as " + n);
    num("002", ":Your host is isekur, running iSekur " ISEKUR_VERSION);
    num("003", ":This bouncer is the board's");
    num("004", "isekur iSekur-" ISEKUR_VERSION " o o");
    num("005", "CHANTYPES=" + s->chantypes + " PREFIX=(" + s->prefix_modes + ")" + s->prefix_chars + " CHANMODES=" + s->chanmodes + " NETWORK=" + net + " CASEMAPPING=rfc1459" +
                   (c.caps.count("draft/chathistory") ? " CHATHISTORY=" + std::to_string(std::max(1, atoi(opt("bnc", "replay").c_str()))) : "") + " :are supported");
    if (std::string motd = opt("bnc", "motd"); motd.empty()) num("422", ":No MOTD");
    else {  // bnc.motd, | between lines
        num("375", ":- isekur Message of the day -");
        for (auto& l : split(motd, '|')) num("372", ":- " + trim(l));
        num("376", ":End of /MOTD command");
    }
    if (c.nick != n) bnc_put(c, ":" + c.nick + " NICK :" + n);
    c.nick = n;
    if (s->state != SS::CONNECTED) bnc_put(c, ":isekur NOTICE " + n + " :The board isn't connected to " + s->name + " right now");
    size_t replay = std::clamp(atoi(opt("bnc", "replay").c_str()), 0, 500);
    auto skip = [&](Buffer* b) { return b->srv != s || b->type == BT::STATUS || (b->type == BT::CHANNEL && !b->joined) || b->name[0] == '*'; };  // *raw is ours
    size_t left = 192 * 1024, chats = std::count_if(bufs.begin(), bufs.end(), [&](auto& x) { return !skip(x.get()); });  // bytes of replay: a fair share each, the newest lines
    for (auto& bp : bufs) {
        Buffer* b = bp.get();
        if (skip(b)) continue;
        if (b->type == BT::CHANNEL) {
            std::string ext;
            if (c.caps.count("extended-join")) {
                auto me_e = b->nicks.find(irc_lower(n));
                ext = " " + (me_e != b->nicks.end() && !me_e->second.account.empty() ? me_e->second.account : "*") + " :" + (me_e != b->nicks.end() ? me_e->second.realname : "");
            }
            bnc_put(c, ":" + n + "!isekur@isekur JOIN " + b->name + ext);
            if (!b->topic.empty()) num("332", b->name + " :" + b->topic);
            std::string names;
            for (auto& [k, e] : b->nicks) {
                names += (names.empty() ? "" : " ") + (c.caps.count("multi-prefix") ? e.prefix : e.prefix.substr(0, 1)) + e.nick + (c.caps.count("userhost-in-names") && !e.host.empty() ? "!" + e.host : "");
                if (names.size() > 400) num("353", "= " + b->name + " :" + names), names.clear();
            }
            if (!names.empty()) num("353", "= " + b->name + " :" + names);
            num("366", b->name + " :End of /NAMES list");
        }
        size_t from = b->lines.size(), low = c.caps.count("draft/chathistory") ? from : from > replay ? from - replay : 0, used = 0, share = left / chats--;  // a chathistory client asks
        while (from > low && (used += b->lines[from - 1].text.size() + 100) <= share) from--;
        left -= std::min(used, share);
        for (size_t i = from; i < b->lines.size(); i++) {
            const Line& x = b->lines[i];
            if (talk_line(x)) bnc_put(c, as_irc(b, x, n, c.cap_time ? "time=" + iso(x.ts) : ""));
        }
    }
    c.room = c.out_bytes + 256 * 1024;
    print(home, LK::INFO, "Bouncer: " + c.user + " attached to " + s->name + " from " + c.ip + (c.passive() ? " (passive)" : ""));
}
int Core::bnc_add(std::shared_ptr<BncClient> c) {
    c->id = bnc_next++;
    bncs.push_back(std::move(c));
    return bncs.back()->id;
}
void Core::bnc_drop(int id) {
    bncs.erase(std::remove_if(bncs.begin(), bncs.end(), [&](auto& c) { return c->id == id; }), bncs.end());
}
