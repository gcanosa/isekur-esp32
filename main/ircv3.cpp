// IRCv3 beyond the basics, as the full iSekur does it: chathistory (a channel's last lines at join, what was said while
// the board was away), replies, reactions, +typing, message redaction, read markers shared between your clients,
// SASL SCRAM-SHA-256 and EXTERNAL, and soju's network list (one login, every network).
#include "irc.h"
#include <algorithm>
#include <cstring>

static const size_t PAGE = 100;  // what the webchat gets of a tab redrawn

static std::string plain(const std::string& s) {
    std::string o;
    mirc_walk(s, {}, [&](uint32_t c, const Style&) { utf8_put(o, c); });
    return o;
}
static std::string snippet(const std::string& text) {  // a short quote: no colors, 40 characters
    std::string p = plain(text), o;
    if (p.rfind("[only ", 0) == 0)  // the channel-context marker isn't what was said
        if (size_t e = p.find(' ', 6); e != std::string::npos) p.erase(0, e + 1);
    size_t i = 0, n = 0;
    while (i < p.size() && n < 40) {
        size_t a = i;
        utf8_next(p, i);
        o += p.substr(a, i - a), n++;
    }
    return "“" + o + (i < p.size() ? "…" : "") + "”";
}
static bool talk(const Line& l) { return l.kind == LK::MSG || l.kind == LK::ACTION || l.kind == LK::NOTICE; }
static time_t newest_talk(const Buffer* b) {
    for (auto it = b->lines.rbegin(); it != b->lines.rend(); ++it)
        if (talk(*it) && it->ts > 1700000000) return it->ts;
    return 0;
}
static void redraw(Core& c, Buffer* b) {  // the webchat gets the tab again
    c.ver++;
    if (c.cast) c.cast(c.web_lines(b, "lines", b->lines.size() - std::min(b->lines.size(), PAGE), b->lines.size()));
}

bool Core::tag_ok(Server* s, const char* tag) const {  // 005 CLIENTTAGDENY: "*,-typing" all but typing; "draft/react" just that
    if (!s->caps.count("message-tags")) return false;
    auto base = [](std::string t) { if (t.rfind("draft/", 0) == 0) t.erase(0, 6); return t; };
    bool all = false, listed = false, except = false;
    for (auto& w : split(s->tagdeny, ',')) {
        if (w == "*") all = true;
        else if (!w.empty() && w[0] == '-' && base(w.substr(1)) == base(tag)) except = true;
        else if (base(w) == base(tag)) listed = true;
    }
    return !(listed || (all && !except));
}
Line* Core::by_msgid(Buffer* b, const std::string& id) {
    if (!b || id.empty()) return nullptr;
    for (auto it = b->lines.rbegin(); it != b->lines.rend(); ++it) if (it->msgid == id) return &*it;
    return nullptr;
}
Buffer* Core::whisper_buf(Server* s, const std::string& id, const std::string& peer) {
    for (auto& b : bufs)
        if (b->srv == s && b->type == BT::CHANNEL)
            if (Line* l = by_msgid(b.get(), id); l && irc_lower(l->more().whisper) == irc_lower(peer)) return b.get();
    return nullptr;
}
std::string Core::quote_of(Buffer* b, const std::string& msgid) {
    Line* l = by_msgid(b, msgid);
    return "\x03" "14↪ " + (l ? (l->self ? std::string("you") : l->nick) + ": " + snippet(l->text) : std::string("an earlier message")) + "\x0f ";
}

// ---- history -----------------------------------------------------------------------------------
void Core::hist_fetch(Server* s, Buffer* b) {
    if (!s->caps.count("draft/chathistory") && !s->caps.count("chathistory")) return;
    int n = std::clamp(atoi(opt("server." + s->name, "history_fetch").c_str()), 0, 500);
    if (s->hist_max > 0) n = std::min(n, s->hist_max);
    if (!n || b->type == BT::STATUS || b->name[0] == '*') return;
    time_t t = newest_talk(b);  // what came since then, else the latest
    send(s, "CHATHISTORY " + (t ? "AFTER " + b->name + " timestamp=" + iso_time(t) : "LATEST " + b->name + " *") + " " + std::to_string(n));
}
// a batch is over: its lines go in by time, the ones the tab has already left out, never logged (they were, or happened while the board was away)
static void hist_merge(Core& c, Server* s, Server::Hist&& h) {
    // a private message already shown in its channel: not again in a query
    h.lines.erase(std::remove_if(h.lines.begin(), h.lines.end(), [&](const Line& l) { return !l.msgid.empty() && c.whisper_buf(s, l.msgid, h.target); }), h.lines.end());
    Buffer* b = c.find(s, h.target);
    if (!b && !s->chantypes.empty() && s->chantypes.find(h.target[0]) == std::string::npos && c.bufs.size() < MAX_BUFS && !h.lines.empty())
        b = c.open(s, BT::QUERY, h.target);
    if (!b) return;
    std::set<std::string> ids;
    for (auto& l : b->lines) if (!l.msgid.empty()) ids.insert(l.msgid);
    auto same = [&](const Line& n) {
        if (!n.msgid.empty()) return ids.count(n.msgid) > 0;
        return std::any_of(b->lines.begin(), b->lines.end(), [&](const Line& l) { return l.ts == n.ts && l.nick == n.nick && l.text == n.text; });
    };
    size_t added = 0;
    bool news = false, hi = false;
    time_t last = newest_talk(b);
    std::stable_sort(h.lines.begin(), h.lines.end(), [](auto& a, auto& z) { return a.ts < z.ts; });
    for (auto& n : h.lines) {
        if (same(n)) continue;
        auto at = b->lines.end();
        while (at != b->lines.begin() && std::prev(at)->ts > n.ts) --at;
        if (n.ts > last && talk(n) && !n.self) news = true, hi |= n.hilight;
        if (!n.msgid.empty()) ids.insert(n.msgid);
        b->lines.insert(at, std::move(n)), added++;
    }
    if (!added) return;
    b->added += added;
    size_t max = std::clamp(atoi(c.opt("general", "scrollback").c_str()), 50, 1000);
    while (b->lines.size() > max) b->lines.pop_front();
    if (news && b != c.active) b->activity = std::max(b->activity, hi || b->type == BT::QUERY ? 3 : 2), b->unread++;
    b->web_dirty = true, redraw(c, b);
}

// ---- what came in ------------------------------------------------------------------------------
bool Core::v3_line(Server* s, const Msg& m) {
    const std::string& c = m.cmd;
    auto tagv = [&](const char* name) {  // a client tag, final or draft: "reply" -> +reply or +draft/reply
        auto t = m.tags.find(std::string("+") + name);
        if (t == m.tags.end()) t = m.tags.find(std::string("+draft/") + name);
        return t == m.tags.end() ? std::string() : t->second;
    };
    bool self = !m.nick.empty() && irc_lower(m.nick) == irc_lower(s->nick);
    auto chat_of = [&](std::string t) -> Buffer* {
        while (t.size() > 1 && s->prefix_chars.find(t[0]) != std::string::npos) t.erase(0, 1);  // @#chan
        bool chan = !t.empty() && s->chantypes.find(t[0]) != std::string::npos;
        return find(s, chan || self ? t : m.nick);
    };
    if (c == "BATCH") {
        const std::string& ref = m.p(0);
        if (ref.size() < 2) return true;
        std::string id = ref.substr(1);
        if (ref[0] == '+' && ((m.p(1).find("chathistory") != std::string::npos && m.p(1) != "draft/chathistory-targets" && m.p(1) != "chathistory-targets") || m.p(1) == "znc.in/playback")) {
            if (s->hist.size() < 8) s->hist[id] = {m.p(2), {}};
        } else if (ref[0] == '+' && m.p(1) == "draft/multiline" && m.params.size() > 2) {
            if (s->multi.size() < 4) s->multi[id] = Server::Multi{m, "PRIVMSG", {}};
        } else if (ref[0] == '+' && (m.p(1) == "netsplit" || m.p(1) == "netjoin")) {
            if (s->splits.size() < 4) s->splits[id] = Server::Split{m.p(1) == "netjoin", m.p(2), m.p(3), {}};
        } else if (ref[0] == '-') {
            if (auto sp = s->splits.find(id); sp != s->splits.end()) {  // "Netsplit a <-> b: x, y quit", "Netsplit over a <-> b: x, y joined"
                const Server::Split& x = sp->second;
                for (auto& [name, w] : x.who)
                    if (Buffer* b = find(s, name)) {
                        std::string list;
                        for (auto& n : w.first) list += (list.empty() ? "" : ", ") + n;
                        if (w.second > (int)w.first.size()) list += " and " + std::to_string(w.second - (int)w.first.size()) + " more";
                        print(b, x.join ? LK::JOIN : LK::QUIT, (x.join ? "Netsplit over " : "Netsplit ") + x.a + " <-> " + x.b + ": " + list + (x.join ? " joined" : " quit"));
                    }
                s->splits.erase(sp);
            }
            if (auto h = s->hist.find(id); h != s->hist.end()) {
                Server::Hist x = std::move(h->second);
                s->hist.erase(h), hist_into = nullptr;  // a batch that ends inside itself: its lines are gone
                hist_merge(*this, s, std::move(x));
            }
            if (auto mu = s->multi.find(id); mu != s->multi.end()) {  // draft/multiline: one message of many lines, each shown as a line of its own (the batch's time, and its msgid on the first)
                Server::Multi done = std::move(mu->second);
                s->multi.erase(mu);
                for (size_t i = 0; i < done.lines.size(); i++) {
                    Msg x;
                    x.tags = done.open.tags, x.prefix = done.open.prefix, x.nick = done.open.nick, x.cmd = done.cmd, x.params = {done.open.p(2), done.lines[i]};
                    line_ts = x.tags.count("time") ? parse_server_time(x.tags["time"]) : 0;
                    cur_msgid = i || !x.tags.count("msgid") ? "" : x.tags["msgid"];
                    hist_into = nullptr;
                    if (auto bt = x.tags.find("batch"); bt != x.tags.end())
                        if (auto h = s->hist.find(bt->second); h != s->hist.end() && h->second.lines.size() < 500) hist_into = &h->second.lines;
                    line(s, x);
                }
            }
        }
        return true;
    }
    if (c == "ACK") return true;  // labeled-response: a labeled command with nothing to say
    if ((c == "PRIVMSG" || c == "NOTICE") && m.tags.count("batch")) {  // a draft/multiline line: kept for its batch's end
        auto mu = s->multi.find(m.tags.at("batch"));
        if (mu != s->multi.end()) {
            auto& ls = mu->second.lines;
            if (ls.size() < 200) {
                if (m.tags.count("draft/multiline-concat") && !ls.empty()) ls.back() += m.p(1);
                else ls.push_back(m.p(1));
            }
            mu->second.cmd = c;
            return true;
        }
    }
    if (hist_into && (c == "JOIN" || c == "PART" || c == "KICK" || c == "QUIT" || c == "NICK" || c == "MODE" || c == "TOPIC")) {  // draft/event-playback: what happened before, as a line of the replay and nothing else
        std::string host = m.prefix.find('!') == std::string::npos ? "" : " (" + m.prefix.substr(m.prefix.find('!') + 1) + ")";
        auto because = [&](size_t i) { return m.p(i).empty() ? "" : " (" + m.p(i) + ")"; };
        if (c == "JOIN" && !self) {
            std::string acct = m.params.size() > 2 && m.p(1) != "*" ? " [" + m.p(1) + "]" : "";
            Line l{line_ts ? line_ts : time(nullptr), LK::JOIN, m.nick, m.nick + host + acct + " has joined " + m.p(0)};
            l.msgid = cur_msgid, hist_into->push_back(std::move(l));
        } else if (c == "PART" || c == "KICK") {
            std::string who = c == "KICK" ? m.p(1) : m.nick;
            Line l{line_ts ? line_ts : time(nullptr), LK::PART, who, c == "KICK" ? who + " was kicked by " + m.nick + because(2) : who + host + " has left " + m.p(0) + because(1)};
            l.msgid = cur_msgid, hist_into->push_back(std::move(l));
        } else if (c == "QUIT") {
            Line l{line_ts ? line_ts : time(nullptr), LK::QUIT, m.nick, m.nick + host + " has quit" + because(0)};
            l.msgid = cur_msgid, hist_into->push_back(std::move(l));
        } else if (c == "NICK") {
            Line l{line_ts ? line_ts : time(nullptr), LK::NICK, m.nick, m.nick + " is now known as " + m.p(0)};
            l.msgid = cur_msgid, hist_into->push_back(std::move(l));
        }
        return true;
    }
    if (c == "CHATHISTORY") {  // a TARGETS reply: someone wrote while we were away
        const std::string& who = m.p(1);
        if (m.p(0) != "TARGETS" || who.empty() || who[0] == '*' || s->chantypes.find(who[0]) != std::string::npos) return true;
        Buffer* b = find(s, who);
        if (!b)  // the last thing they said us is in a channel's tab (channel-context): no empty query for it
            for (auto& x : bufs)
                if (x->srv == s && x->type == BT::CHANNEL)
                    for (auto& l : x->lines)
                        if (l.ts >= parse_server_time(m.p(2)) && irc_lower(l.more().whisper) == irc_lower(who)) return true;
        if (!b && bufs.size() < MAX_BUFS) b = open(s, BT::QUERY, who);
        if (b) hist_fetch(s, b);
        return true;
    }
    if (c == "TAGMSG") {
        Buffer* b = chat_of(m.p(0));
        std::string only;  // a reaction to a private line that is shown in its channel
        if (Buffer* cb = whisper_buf(s, tagv("reply"), self ? m.p(0) : m.nick)) b = cb, only = "\x02[only " + (self ? m.p(0) : std::string("you")) + "]\x02 ";
        if (!b) return true;
        if (auto ty = m.tags.find("+typing"); ty != m.tags.end() && !self && !hist_into) {
            if (ty->second == "active") b->typing[irc_lower(m.nick)] = now_ms() + 6000;
            else b->typing.erase(irc_lower(m.nick));
            changed(b);
        }
        if (std::string r = tagv("react"); !r.empty()) {
            Line* t = by_msgid(b, tagv("reply"));
            std::string to = !t ? "" : " to " + (t->self ? std::string("your") : t->nick + "'s") + " message " + snippet(t->text);
            if (r.size() > 64) r.resize(64);
            print(b, LK::INFO, only + (self ? std::string("You") : m.nick) + " reacted " + r + to, m.nick, self);
        }
        return true;
    }
    if (c == "REDACT") {  // draft/message-redaction: REDACT target msgid [:reason]
        Buffer* b = chat_of(m.p(0));
        Line* l = by_msgid(b, m.p(1));
        if (!l)  // a private one shown in a channel's tab
            if ((b = whisper_buf(s, m.p(1), self ? m.p(0) : m.nick))) l = by_msgid(b, m.p(1));
        if (!l) return true;
        bool own = irc_lower(l->nick) == irc_lower(m.nick);
        // the log keeps the message as it was said: a deleted message can't hide abuse from the one who logs it
        log_line(b, Line{time(nullptr), LK::INFO, "", m.nick + " deleted " + (own ? "their" : l->nick + "'s") + " message " + snippet(l->text)});
        l->text = "\x1d\x03" "14[message deleted" + (own ? std::string() : " by " + m.nick) + (m.p(2).empty() ? "" : ": " + m.p(2)) + "]\x0f";
        l->hilight = false, l->extra.reset();
        redraw(*this, b);
        return true;
    }
    if (c == "MARKREAD") {  // draft/read-marker: read up to then on some client of ours
        Buffer* b = find(s, m.p(0));
        time_t t = b && m.p(1).rfind("timestamp=", 0) == 0 ? parse_server_time(m.p(1).substr(10)) : 0;
        if (!t) return true;
        b->read_sent = std::max(b->read_sent, t);
        if (t >= newest_talk(b) && (b->activity || b->unread)) b->activity = b->unread = 0, changed(b);
        return true;
    }
    if (c == "BOUNCER") {  // soju.im/bouncer-networks: NETWORK id name=..;host=.. (or * when it's gone)
        if (m.p(0) != "NETWORK" || !opt("server." + s->name, "bouncer_netid").empty()) return true;
        const std::string& id = m.p(1);
        Server* child = nullptr;
        for (auto& x : servers) if (opt("server." + x->name, "bouncer_of") == s->name && opt("server." + x->name, "bouncer_netid") == id) child = x.get();
        if (m.p(2) == "*") {  // deleted in soju
            if (child) {
                print(s->status, LK::INFO, "soju: " + child->name + " is gone");
                cfg.erase("server." + child->name), save = true, drop_server(child);
            }
            return true;
        }
        std::map<std::string, std::string> a;
        for (auto& kv : split(m.p(2), ';')) {
            size_t eq = kv.find('=');
            Msg t;  // the values are tag-escaped
            irc_parse("@x=" + (eq == std::string::npos ? "" : kv.substr(eq + 1)) + " X", t);
            a[kv.substr(0, eq)] = t.tags["x"];
        }
        if (child) return true;  // known; its state comes over its own connection
        std::string nm;
        for (char ch : a["name"].empty() ? "net" + id : a["name"]) nm += isalnum((unsigned char)ch) || ch == '-' || ch == '_' ? ch : '_';
        nm = s->name + "/" + nm.substr(0, 24);
        if (by_name(nm)) return true;
        std::string ps = "server." + s->name, cs = "server." + nm;
        for (const char* k : {"host", "port", "tls", "tls_verify", "nick", "sasl_user", "sasl_pass", "sasl_mech", "password", "tls_cert", "bouncer_passive", "bouncer_ignores"})
            if (auto it = cfg[ps].find(k); it != cfg[ps].end()) cfg[cs][k] = it->second;
        cfg[cs]["bouncer_of"] = s->name, cfg[cs]["bouncer_netid"] = id, save = true;
        if (Server* x = add_server(nm)) {
            x->want = true;
            print(s->status, LK::INFO, "soju: " + nm + " (" + a["host"] + ") added; /server del " + nm + " leaves it out here");
        } else cfg.erase(cs);
        return true;
    }
    return false;
}

void Core::v3_registered(Server* s) {  // after 001
    if (s->caps.count("soju.im/bouncer-networks") && opt("server." + s->name, "bouncer_netid").empty()) send(s, "BOUNCER LISTNETWORKS");
    if ((s->caps.count("draft/chathistory") || s->caps.count("chathistory")) && clock_ok) {  // private chats that had news while we were away
        time_t now = time(nullptr), since = s->hist_since ? s->hist_since : now - 86400;
        send(s, "CHATHISTORY TARGETS timestamp=" + iso_time(since) + " timestamp=" + iso_time(now + 60) + " 50");
    }
}

// ---- avatars: IRCv3 metadata's "avatar" key, a picture's address. The webchat draws them (web/index.html) ----
static const size_t MAX_AVATARS = 1000;  // ponytail: past that a network's newcomers go without; the addresses are the server's to choose, the memory ours
bool avatar_ok(const std::string& v) {  // 480: with its command it has to fit a line
    return v.rfind("https://", 0) == 0 && v.size() > 8 && v.size() <= 480 && std::none_of(v.begin(), v.end(), [](unsigned char c) { return c <= ' ' || c == 127; });
}
void Core::avatar_keep(Server* s, const std::string& url) {
    std::string& was = cfg["server." + s->name]["avatar_url"];
    if (was != url) was = url, save = true;
}
void Core::avatar_changed(Server* s, const std::string& k) {
    for (auto& b : bufs) {
        if (b->srv != s) continue;
        if (b->nicks.count(k)) b->web_nk.insert(k);
        else if (b->type == BT::QUERY && (k == irc_lower(s->nick) || irc_lower(b->name) == k)) b->web_dirty = true;
    }
}
void Core::blocks_start(Server* s) {
    std::string sec = "server." + s->name;
    if (!on(sec, "bouncer_ignores") || !s->soju() || !s->caps.count("draft/metadata-2")) return;
    if (opt(sec, "bouncer_netid").empty() && s->caps.count("soju.im/bouncer-networks")) return;  // the bouncer itself: nobody to block
    send(s, "METADATA * SUB soju.im/blocked");
}
void Core::avatar_start(Server* s) {
    if (!s->has_avatars()) return;
    send(s, "METADATA * SUB avatar");
    avatar_send(s);
}
void Core::avatar_send(Server* s) {
    if (s->state != SS::CONNECTED || !s->has_avatars()) return;
    std::string url = sopt(s, "avatar_url");
    avatar_put(s, avatar_ok(url) ? url : "");
}
void Core::avatar_put(Server* s, const std::string& url) {
    auto have = s->avatars.find(irc_lower(s->nick));
    bool got = have != s->avatars.end();
    if (url.empty() ? !got && s->av_sent.empty() : got && have->second == url && s->av_sent == url) return;
    s->av_sent = url;
    if (!url.empty()) return send(s, "METADATA * SET avatar :" + url);
    send(s, "METADATA * CLEAR");
    if (got) avatar_changed(s, s->avatars.extract(have).key());
}
void Core::avatar_switch(Server* s) {
    bool on = son(s, "avatars"), have = s->caps.count("draft/metadata-2");
    if (s->state != SS::CONNECTED || on == have || !s->caps_ls.count("draft/metadata-2") || s->soju()) return;
    if (!on) avatar_put(s, "");  // off: nobody sees ours either
    send(s, std::string("CAP REQ :") + (on ? "" : "-") + "draft/metadata-2");
    if (!on) avatars_drop(s);
}
void Core::avatar_forget(Server* s, const std::string& nick) {
    std::string k = irc_lower(nick);
    if (!s->avatars.count(k) || k == irc_lower(s->nick) || s->online.count(k)) return;
    for (auto& b : bufs)
        if (b->srv == s && (b->nicks.count(k) || (b->type == BT::QUERY && irc_lower(b->name) == k))) return;
    s->avatars.erase(k);
}
void Core::avatars_drop(Server* s) {
    bool any = !s->avatars.empty();
    s->avatars.clear(), s->av_sent.clear(), s->av_ask.clear(), s->av_sync.clear();
    if (any) for (auto& b : bufs) if (b->srv == s) b->web_dirty = b->web_nicks = true;
}
std::string Core::avatar_of(Server* s, const std::string& key, const std::string& host) {
    if (!s || s->avatars.empty()) return "";
    auto a = s->avatars.find(key);
    return a == s->avatars.end() || ignored(s, key + "!" + (host.empty() ? "@" : host)) ? "" : a->second;  // a host not known yet: nick!*@* still matches
}
// METADATA nick avatar * :url, or the same after a 761 and our nick (a GET, a SET; Ergo's news). No url, 766: they have none
bool Core::avatar_line(Server* s, const Msg& m) {
    const std::string& c = m.cmd;
    // soju's own keys (pinned, muted, blocked), told to every client on the network. blocked is its ignore list: METADATA nick
    // soju.im/blocked * 1, all of them when we subscribe (then the 770) and each change from then on, ours or another client's
    if (const std::string& key = m.p(c == "761" ? 2 : 1); (c == "METADATA" || c == "761" || c == "770") && key.rfind("soju.im/", 0) == 0) {
        if (key != "soju.im/blocked" || !s->caps.count("draft/metadata-2")) return true;
        if (c == "770") s->blocks = true;
        if (c != "METADATA") return true;
        std::string who = m.p(0), k = irc_lower(who);
        bool yes = m.p(3) == "1", news = yes ? s->blocked.insert(k).second : s->blocked.erase(k) > 0;
        if (news && s->blocks) did((yes ? "Ignoring " : "No longer ignoring ") + who + " on " + s->name + " (kept by the bouncer, for all your clients there)");
        return true;
    }
    if (c == "770") return true;  // subscribed
    if (c == "774") {  // too big a channel to send its avatars with the join: ask in p(2) seconds, once per join
        s->av_sync.insert({irc_lower(m.p(1)), time(nullptr) + std::clamp(atoi(m.p(2).c_str()), 1, 3600)});
        return true;
    }
    size_t i = c != "METADATA";
    if ((i && c != "761" && c != "766") || m.p(i + 1) != "avatar") return false;
    std::string who = m.p(i) == "*" ? s->nick : m.p(i), k = irc_lower(who), url = c == "766" ? "" : m.p(i + 3);
    if (who.empty() || s->chantypes.find(who[0]) != std::string::npos || !son(s, "avatars")) return true;
    if (!avatar_ok(url)) url.clear();  // not an https:// address: no picture
    bool me = k == irc_lower(s->nick), asked = s->av_ask.erase(k), had = s->avatars.count(k), changed = (had ? s->avatars[k] : "") != url;
    if (url.empty()) s->avatars.erase(k);
    else if (had || me || s->avatars.size() < MAX_AVATARS) s->avatars[k] = url;
    if (asked) {
        Buffer* to = typed_tab(s);  // the tab it was typed in
        print(to ? to : on_screen(s), LK::INFO, (me ? "Your picture on " + s->name : who + "'s picture") + ": " + (url.empty() ? "none" : url));
        if (me && !url.empty()) avatar_keep(s, url);
        if (!me) avatar_forget(s, who);  // asked about a stranger
    } else if (!i && me && url.empty() && (had || !s->av_sent.empty())) {  // not our doing: an oper, or another client on this session
        print(s->status, LK::INFO, "Your picture was taken away on " + s->name + ": /avatar sets another");
        s->av_sent.clear(), avatar_keep(s, "off");
    }
    if (changed) avatar_changed(s, k);
    return true;
}

// ---- what goes out -----------------------------------------------------------------------------
void Core::mark_read(Buffer* b) {
    Server* s = b ? b->srv : nullptr;
    if (!s || s->state != SS::CONNECTED || !s->caps.count("draft/read-marker") || s->markread_off || b->type == BT::STATUS || b->name[0] == '*') return;
    time_t t = newest_talk(b);
    if (t <= b->read_sent) return;
    int was = s->label_buf;  // /markall: these aren't what was typed, so no label each
    b->read_sent = t, s->label_buf = 0, send(s, "MARKREAD " + b->name + " timestamp=" + iso_time(t, ".999Z")), s->label_buf = was;
}
void Core::typed(Buffer* b, const std::string& text) {
    Server* s = b ? b->srv : nullptr;
    if (!s || s->state != SS::CONNECTED || b->type == BT::STATUS || b->name[0] == '*' || !on("general", "send_typing") || !tag_ok(s, "typing")) return;
    bool empty = text.empty() || text[0] == '/';
    long long now = now_ms();
    if (empty) {
        if (s->typing_at && s->typing_to == b->name) send(s, "@+typing=done TAGMSG " + b->name);
        s->typing_at = 0;
    } else if (now - s->typing_at > 3000 || s->typing_to != b->name) s->typing_at = now, s->typing_to = b->name, send(s, "@+typing=active TAGMSG " + b->name);
}

// ---- SASL: PLAIN, SCRAM-SHA-256, EXTERNAL --------------------------------------------------------
std::string Core::sasl_pick(Server* s) {
    std::string sec = "server." + s->name, want = opt(sec, "sasl_mech"), offered = s->cap_vals["sasl"];
    if (!on(sec, "auto_identify")) return "";
    bool pass = !opt(sec, "sasl_pass").empty();
    auto has = [&](const char* m) { return offered.empty() ? strcmp(m, "PLAIN") == 0 : ("," + offered + ",").find(std::string(",") + m + ",") != std::string::npos; };
    if (want == "external") return on(sec, "tls_cert") ? "EXTERNAL" : "";
    // auto, the server lists only EXTERNAL of what we can do (or no password): the board's certificate (SASL 3.2)
    if (want == "auto" && on(sec, "tls_cert") && has("EXTERNAL") && (!pass || (!offered.empty() && !has("PLAIN") && !has("SCRAM-SHA-256")))) return "EXTERNAL";
    if (!pass) return "";
    if (want == "plain") return "PLAIN";
    if (want == "scram") return "SCRAM-SHA-256";
    return has("SCRAM-SHA-256") ? "SCRAM-SHA-256" : "PLAIN";  // auto: the one that never sends the password
}
void Core::sasl_step(Server* s, const std::string& in) {
    std::string sec = "server." + s->name, u = opt(sec, "sasl_user").empty() ? s->nick : opt(sec, "sasl_user"), p = opt(sec, "sasl_pass");
    auto out = [&](const std::string& raw) {
        std::string a = b64(raw);
        for (size_t i = 0; i <= a.size(); i += 400) send(s, "AUTHENTICATE " + (i == a.size() ? "+" : a.substr(i, 400)));
    };
    auto fail = [&](const std::string& why) { print(s->status, LK::ERROR, "SASL: " + why), send(s, "AUTHENTICATE *"); };
    if (s->sasl_mech == "PLAIN") { if (in == "+") out(u + '\0' + u + '\0' + p); return; }
    if (s->sasl_mech == "EXTERNAL") { if (in == "+") send(s, "AUTHENTICATE +"); return; }
    if (s->sasl_mech != "SCRAM-SHA-256") return;
    if (in == "+" && s->scram_bare.empty()) {  // client-first
        std::string name;
        for (char ch : u) name += ch == '=' ? "=3D" : ch == ',' ? "=2C" : std::string(1, ch);
        s->scram_nonce = b64(rnd_bytes(18)), s->scram_bare = "n=" + name + ",r=" + s->scram_nonce;
        return out("n,," + s->scram_bare);
    }
    std::string msg = unb64(in);
    std::map<char, std::string> f;
    for (auto& kv : split(msg, ',')) if (kv.size() > 1 && kv[1] == '=') f[kv[0]] = kv.substr(2);
    if (!s->scram_server_sig.empty()) {  // server-final: it proves it knew the password too
        if (f['v'] != s->scram_server_sig) return fail("the server's proof is wrong: not logged in");
        s->scram_server_sig.clear();
        return send(s, "AUTHENTICATE +");
    }
    long iter = atol(f['i'].c_str());
    if (f['r'].rfind(s->scram_nonce, 0) != 0 || f['s'].empty()) return fail("the server's answer doesn't fit");
    if (iter < 1 || iter > 100000) return fail("the server wants " + std::to_string(iter) + " rounds: too many for the board");
    std::string final_wo = "c=biws,r=" + f['r'], auth = s->scram_bare + "," + msg + "," + final_wo;
    run([p, salt = unb64(f['s']), iter] { return pbkdf2_sha256(p, salt, (uint32_t)iter); }, [this, name = s->name, nonce = s->scram_nonce, final_wo, auth](const std::string& salted) {
        Server* s = by_name(name);
        if (!s || s->scram_nonce != nonce || s->scram_bare.empty()) return;  // gone, or another connection's login by now
        std::string ck = hmac256(salted, "Client Key"), sig = hmac256(sha256(ck), auth);
        if (salted.empty() || ck.empty() || sig.empty()) return print(s->status, LK::ERROR, "SASL: couldn't compute the proof"), send(s, "AUTHENTICATE *");
        std::string proof = ck;
        for (size_t i = 0; i < proof.size(); i++) proof[i] ^= sig[i];
        s->scram_server_sig = b64(hmac256(hmac256(salted, "Server Key"), auth));
        std::string a = b64(final_wo + ",p=" + b64(proof));
        for (size_t i = 0; i <= a.size(); i += 400) send(s, "AUTHENTICATE " + (i == a.size() ? "+" : a.substr(i, 400)));
    });
}

// ---- /reply, /react, /redact ---------------------------------------------------------------------
bool Core::v3_cmd(Buffer* b, const std::string& cmd, std::string args) {
    if (cmd == "certfp") {
        if (cert_fp.empty()) return print(b, LK::ERROR, "The board has no certificate"), true;
        print(b, LK::INFO, "The board's certificate, SHA-256: " + cert_fp);
        print(b, LK::INFO, "To log in with it: /set server.<name>.tls_cert on, /reconnect, then /msg NickServ CERT ADD " + cert_fp +
                               " (Libera, OFTC...). /set server.<name>.sasl_mech external then logs in by it alone");
        return true;
    }
    if (cmd != "reply" && cmd != "react" && cmd != "redact") return false;
    Server* s = b->srv;
    auto err = [&](const std::string& e) { print(b, LK::ERROR, e); return true; };
    if (!s || b->type == BT::STATUS) return err("Only in a channel or a private chat");
    if (s->state != SS::CONNECTED) return err("Not connected to " + s->name);
    // the message it's about: the last one here, or the last by that nick
    auto pick = [&](const std::string& nick, bool mine) -> Line* {
        for (auto it = b->lines.rbegin(); it != b->lines.rend(); ++it)
            if (talk(*it) && (!it->msgid.empty() || (!mine && !it->more().whisper.empty())) && (mine ? it->self : !it->self && (nick.empty() || irc_lower(it->nick) == irc_lower(nick)))) return &*it;
        return nullptr;
    };
    if (cmd == "redact") {
        if (!s->caps.count("draft/message-redaction")) return err(s->name + " doesn't let messages be deleted");
        Line* l = pick("", true);
        if (!l) return err("No message of yours to delete here (it needs a msgid: echo-message)");
        send(s, "REDACT " + (l->more().whisper.empty() ? b->name : l->more().whisper) + " " + l->msgid + (trim(args).empty() ? "" : " :" + trim(args)));
        return true;
    }
    std::string first = word(args), nick;
    if (cmd == "reply") {
        if (!first.empty() && b->nicks.count(irc_lower(first)) && !trim(args).empty()) nick = first;
        else args = trim(first + " " + args);
        if (trim(args).empty()) return err("Usage: /reply nick text (in a channel or query tab)");
    } else {
        if (first.empty()) return err("Usage: /react emoji [nick] (in a channel or query tab)");
        nick = word(args);
    }
    Line* l = pick(nick, false);
    if (!l) return err(nick.empty() ? "Nothing here to answer (only messages with an id: the server gives them)" : "No message from " + nick + " here");
    std::string id = l->msgid, peer = l->more().whisper;  // peer: a private line, answered privately, never in the channel
    bool tagged = !id.empty() && tag_ok(s, cmd == "reply" ? "draft/reply" : "draft/react");
    if (!tagged && (cmd == "react" || peer.empty())) return err(s->name + " doesn't take " + (cmd == "reply" ? "replies" : "reactions"));
    if (!peer.empty() && s->e2e.count(irc_lower(peer))) return err("You have an /e2e session with " + peer + ": answer in its query (/query " + peer + ")");
    std::string ctx = !peer.empty() && tag_ok(s, "draft/channel-context") ? "+draft/channel-context=" + escape_tag(b->name) : "";
    if (cmd == "react") {
        send(s, "@+draft/react=" + escape_tag(first) + ";+draft/reply=" + escape_tag(id) + (ctx.empty() ? "" : ";" + ctx) + " TAGMSG " + (peer.empty() ? b->name : peer));
        if (!s->caps.count("echo-message")) print(b, LK::INFO, (peer.empty() ? "" : "\x02[only " + peer + "]\x02 ") + "You reacted " + first + " to " + (l->nick) + "'s message " + snippet(l->text), s->nick, true);
        return true;
    }
    if (tagged) say_tags = "+draft/reply=" + escape_tag(id), say_prefix = quote_of(b, id);
    if (!ctx.empty()) say_tags += (say_tags.empty() ? "" : ";") + ctx;
    say_to = peer;
    say(b, args, LK::MSG);
    say_tags.clear(), say_prefix.clear(), say_to.clear();
    return true;
}

// ---- draft/multiline: a paste of chat as one message in a BATCH (a line over 350 bytes goes on in multiline-concat parts) -------------
bool Core::multi_paste(Buffer* b, const std::vector<std::string>& ls) {
    Server* s = b->srv;
    if (!s || ls.size() < 2 || s->state != SS::CONNECTED || !s->caps.count("draft/multiline") || (b->type != BT::CHANNEL && b->type != BT::QUERY) || b->name[0] == '*' ||
        (b->type == BT::CHANNEL && !b->joined) || e2e_on(b))
        return false;
    size_t bytes = 0, max_bytes = 0, max_lines = 0;
    for (auto& l : ls) {
        if (l[0] == '/' && l.rfind("//", 0) != 0) return false;  // commands in it: not a paste of chat
        bytes += l.size() + 1;
    }
    for (auto& kv : split(s->cap_vals["draft/multiline"], ',')) {
        if (kv.rfind("max-bytes=", 0) == 0) max_bytes = (size_t)atol(kv.c_str() + 10);
        if (kv.rfind("max-lines=", 0) == 0) max_lines = (size_t)atol(kv.c_str() + 10);
    }
    if ((max_bytes && bytes > max_bytes) || (max_lines && ls.size() > max_lines)) return false;
    std::string ref = "m" + std::to_string(now_ms());
    send(s, "BATCH +" + ref + " draft/multiline " + b->name);
    for (auto l : ls) {
        if (l[0] == '/') l.erase(0, 1);
        for (size_t i = 0; i < l.size();) {
            size_t e = std::min(l.size(), i + 350);
            while (e < l.size() && e > i + 1 && ((unsigned char)l[e] & 0xc0) == 0x80) e--;
            send(s, "@batch=" + ref + (i ? ";draft/multiline-concat" : "") + " PRIVMSG " + b->name + " :" + l.substr(i, e - i));
            i = e;
        }
        if (!s->caps.count("echo-message")) print(b, LK::MSG, l, s->nick, true);  // ponytail: not passed on to bouncer clients
    }
    send(s, "BATCH -" + ref);
    s->typing_at = 0;
    return true;
}
