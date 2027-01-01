// The messages iSekur's own webchat page (web/index.html, unchanged) speaks over /ws. See iSekur's src/web.cpp.
#include "irc.h"
#include <algorithm>
#include <cstdlib>

static std::string num(long long n) { return std::to_string(n); }
static const size_t PAGE = 100;

std::string Core::web_line(const Line& l) {
    static const char* KIND[] = {"msg", "action", "notice", "join", "part", "quit", "nick", "mode", "topic", "info", "error", "host"};
    Day d = day_of(l.ts);
    std::string f = opt("general", "timestamp"), o;
    const LineMore& more = l.more();
    o.reserve(200 + l.nick.size() + l.text.size() + more.em.size());
    o += "{\"id\":", o += num(l.id), o += ",\"ts\":", o += num(l.ts), o += ",\"tf\":", o += json_str(fmt_time(l.ts, f.empty() ? theme.lay("timestamp", "%H:%M") : f));
    o += ",\"dy\":", o += json_str(d.name), o += ",\"de\":", o += num(d.end), o += ",\"k\":\"", o += KIND[(int)l.kind];
    o += "\",\"n\":", o += json_str(l.nick), o += ",\"x\":", o += json_str(l.text);
    o += l.self ? ",\"s\":1" : ",\"s\":0", o += l.hilight ? ",\"h\":1" : ",\"h\":0";
    if (l.typed_at && now_ms && now_ms() - l.typed_at < 2100) o += ",\"ty\":1";
    if (!more.em.empty()) o += ",\"em\":[", o += more.em, o += "]";
    if (l.e2e) o += ",\"e\":1";
    if (l.badge_kind == 's') {  // a server's notice to its opers: its kind and its parts
        Snote n = snote_parse(l);
        o += ",\"sn\":{\"l\":" + json_str(n.label) + ",\"c\":\"" + n.cls + "\",\"p\":[";
        for (auto& [role, s] : n.parts) o += std::string(o.back() == '[' ? "" : ",") + "[\"" + role + "\"," + json_str(s) + "]";
        o += "]}";
    }
    if (l.badge_kind == 'i') o += ",\"bd\":\"INFO\",\"bk\":\"i\"";
    else if (l.badge_kind) o += ",\"bk\":\"", o += l.badge_kind, o += "\"";
    return o += "}";
}
std::string Core::web_lines(Buffer* b, const char* t, size_t from, size_t to) {
    std::string o = std::string("{\"t\":\"") + t + "\",\"buf\":" + num(b->id) + ",\"first\":" + num(b->added - (long long)b->lines.size() + (long long)from) + ",\"lines\":[";
    o.reserve(o.size() + (to - from) * 250);
    for (size_t i = from; i < to; i++) {
        if (i > from) o += ',';
        o += web_line(b->lines[i]);
    }
    return o += "]}";
}
static std::string typing_json(Buffer* b) {
    std::string o;
    for (auto& [k, until] : b->typing) {
        auto it = b->nicks.find(k);
        o += (o.empty() ? "" : ",") + json_str(it != b->nicks.end() ? it->second.nick : b->type == BT::QUERY ? b->name : k);
    }
    return o;
}
std::string Core::web_nick(Server* s, const std::string& key, const Nick& e) {  // [prefix, nick, away, bot, account, real name, avatar]: the last three when known
    std::string av = avatar_of(s, key, e.host);
    return "[" + json_str(e.prefix) + "," + json_str(e.nick) + "," + (e.away ? "1" : "0") + "," + (e.bot ? "1" : "0") +
           (e.account.empty() && e.realname.empty() && av.empty() ? "" : "," + json_str(e.account) + "," + json_str(e.realname)) + (av.empty() ? "" : "," + json_str(av)) + "]";
}
std::string Core::web_buf(Buffer* b, bool nicks) {
    static const char* TYPE[] = {"status", "channel", "query"};
    static const char* STATE[] = {"disconnected", "connecting", "registering", "connected"};
    Server* s = b->srv;
    std::string o = "{\"t\":\"buf\",\"id\":" + num(b->id) + ",\"name\":" + json_str(b->name) + ",\"type\":\"" + TYPE[(int)b->type] + "\",\"srv\":" + json_str(s ? net_label(s) : "cmd") +
                    ",\"net\":" + json_str(s ? s->name : "") + ",\"topic\":" + json_str(b->topic) + ",\"modes\":" + json_str(b->modes) + ",\"home\":" + (s ? "0" : "1") +
                    ",\"fold\":" + (b->collapsed ? "1" : "0") + ",\"q\":" + (b->quiet == 'a' ? "1" : b->quiet == 's' ? "2" : "0") + "," + (fold_flags() ? "\"ef\":" + num(fold_flags()) + "," : std::string()) + (on("dropzone", "enabled") && s && b->type != BT::STATUS ? "\"drop\":1," : "") + "\"mute\":" + std::string(b->muted ? "1" : "0") + ",\"e2e\":" + std::string(e2e_on(b) ? "1" : "0") + ",\"act\":" + num(b->activity) + ",\"unread\":" + num(b->unread) + ",\"joined\":" + (b->joined ? "1" : "0") +
                    ",\"me\":" + json_str(s ? s->nick : "") + ",\"pc\":" + std::string(plug_paste_on(b) ? "0" : "5") + "," + (ask_buf == b && ask_web ? "\"ask\":{\"title\":" + json_str(ask_title) + ",\"label\":" + json_str(ask_label) + ",\"hidden\":" + (ask_hidden ? "true" : "false") + ",\"info\":[" + ask_infos() + "]}," : std::string()) + "\"state\":\"" + (s ? STATE[(int)s->state] : "connected") + "\",\"typing\":[" + typing_json(b) + "],\"prefixes\":" + json_str(s ? s->prefix_chars : "");
    if (s && b->type == BT::QUERY && !s->avatars.empty()) {  // no nick list there: [theirs, ours]
        std::string them = avatar_of(s, irc_lower(b->name), ""), me = avatar_of(s, irc_lower(s->nick), "");
        if (!them.empty() || !me.empty()) o += ",\"av\":[" + json_str(them) + "," + json_str(me) + "]";
    }
    if (nicks) {
        o += ",\"nicks\":[";
        for (auto& [k, e] : b->nicks) o += (o.back() == '[' ? "" : ",") + web_nick(s, k, e);
        o += "]";
    }
    return o + "}";
}
std::string Core::web_order() {
    std::string o = "{\"t\":\"order\",\"ids\":[";
    for (auto& b : bufs) o += (o.back() == '[' ? "" : ",") + num(b->id);
    return o + "]}";
}
std::string Core::web_theme() {
    std::string o = "{\"t\":\"theme\",\"name\":" + json_str(theme.name) + ",\"sb\":1000,\"font\":" + json_str(opt("general", "web_font") == "theme" ? "" : opt("general", "web_font")) +
                    ",\"fsize\":" + json_str(opt("general", "web_font_size").empty() ? theme.lay("font_size", "") : opt("general", "web_font_size")) +
                    ",\"tsa\":" + json_str(opt("general", "timestamp_align")) + ",\"tsh\":" + json_str(opt("general", "timestamp_hover")) + ",\"tree\":" + json_str(opt("general", "web_tree_lines")) + ",\"treew\":" + json_str(opt("general", "web_tree_width")) +
                    ",\"ah\":" + json_str(opt("general", "web_tree_autohide")) + ",\"ub\":" + json_str(opt("general", "web_unread_badge")) + ",\"compact\":" + json_str(opt("general", "web_compact")) + ",\"group\":" + json_str(opt("general", "web_nick_grouping")) + ",\"snf\":" + (on("general", "snotice_format") ? "1" : "0") + ",\"swipe\":" + (on("general", "mobile_gestures") ? "1" : "0") + ",\"ip\":" + (on("general", "input_prompt") ? "1" : "0") + ",\"tn\":" + (on("general", "tab_numbers") ? "1" : "0") + ",\"ico\":" + (on("general", "web_tab_icons") ? "1" : "0") + ",\"logs\":" + std::string(on("general", "log") && !log_dir.empty() ? "1" : "0") + ",\"zen\":null,\"tint\":";
    char tj[64] = "null";  // twilight: the theme goes tinted; the page does its own colors and the pictures
    bool wt = tinted() && opt("twilight", "where") != "terminal";
    if (wt) snprintf(tj, sizeof tj, "[%.3f,%.3f,%.3f,0,%d]", tint[0], tint[1], tint[2], on("twilight", "media") ? 1 : 0);
    o += std::string(tj) + ",\"el\":{";
    RGB dbg = theme.get("default").bg, tbg = theme.get("tabbar").bg;
    if (dbg < 0) dbg = 0x0e0f17;  // the page's own
    auto el = [&](const std::string& k, Style s) {
        if (wt && k == "default") { if (s.bg < 0) s.bg = dbg; if (s.fg < 0) s.fg = 0xd6d8e6; }  // a theme that leaves them to the page: warmed too
        RGB on_tabs = shade({s.fg, tbg < 0 ? dbg : tbg, 0}, dbg, true).fg;
        s = shade(s, dbg, true);
        if (k == "tab_data" || k == "tab_msg" || k == "tab_hilight" || k == "tab_snotices") s.fg = on_tabs;  // the page draws these on the tab list, not on their own background
        o += std::string(o.back() == '{' ? "" : ",") + json_str(k) + ":{\"fg\":" + json_str(rgb_hex(s.fg)) + ",\"bg\":" + json_str(rgb_hex(s.bg)) + ",\"a\":" + num(s.attr) + "}";
    };
    for (auto& [k, s] : theme.el) el(k, s);
    for (auto [k, from] : {std::pair<const char*, const char*>{"note", "hilight"}, {"plugin", "tab_active"}, {"fold", "info"}, {"link", "info"}})
        if (!theme.el.count(k)) el(k, theme.get(from));
    el("tab_snotices", theme.star);  // *snotices, *channels and *raw in the tab list
    o += "},\"lay\":{";
    for (auto& [k, v] : theme.layout) o += std::string(o.back() == '{' ? "" : ",") + json_str(k) + ":" + json_str(v);
    o += std::string(o.back() == '{' ? "" : ",") + "\"complete_suffix\":" + json_str(opt("general", "complete_suffix") == "off" ? "" : opt("general", "complete_suffix")) + "},\"fm\":{";  // [formats] status, prompt and whois: the page lays them out itself
    for (const char* k : {"status", "prompt", "whois", "whowas"})
        if (auto f = theme.formats.find(k); f != theme.formats.end()) o += std::string(o.back() == '{' ? "" : ",") + json_str(k) + ":" + json_str(f->second);
    o += "},\"nicks\":[";
    for (RGB n : theme.nicks) o += std::string(o.back() == '[' ? "" : ",") + json_str(rgb_hex(shade({n, -1, 0}, dbg, true).fg));
    RGB self = on("general", "own_nick_color") && theme.self_nick >= 0 ? theme.self_nick : theme.get("msg_self").fg;  // own_nick_color: a color no other nick has
    o += "],\"self\":" + json_str(rgb_hex(shade({self, -1, 0}, dbg, true).fg)) + ",\"themes\":[";
    for (auto& n : theme_names()) o += std::string(o.back() == '[' ? "" : ",") + json_str(n);
    return o + "]}";
}
std::string Core::web_stat() {
    std::string o = "{\"t\":\"stat\",\"srv\":{";
    for (auto& s : servers) {
        char lag[16];
        snprintf(lag, sizeof lag, "%.1f", s->lag_ms / 1000.0);
        o += std::string(o.back() == '{' ? "" : ",") + json_str(net_label(s.get())) + ":[" + json_str(s->umodes) + "," + lag + "," + (s->away ? "1" : "0") + "]";
    }
    o += "},\"lag\":0,\"info\":[";
    Server* s = active ? active->srv : nullptr;
    bool first = true;
    for (auto& [t, st] : bar_items(s)) {  // /statusbar's items in the webchat's status line too, colored as in the console
        char fg[12] = "";
        if (st.fg >= 0) snprintf(fg, sizeof fg, "#%06x", (unsigned)st.fg & 0xffffff);
        o += std::string(first ? "" : ",") + "[[" + json_str(t) + "," + json_str(fg) + ",\"\"]]", first = false;
    }
    return o + "]}";
}

// all of the session, for a browser that just came; "update" ends it
std::string Core::web_cmds() const {  // [name, usage, summary, aliases]; your aliases after iSekur's own
    std::string o = "{\"t\":\"cmds\",\"list\":[";
    auto add = [&](const std::string& n, const std::string& u, const std::string& sum, const std::string& al) {
        o += std::string(o.back() == '[' ? "" : ",") + "[" + json_str(n) + "," + json_str(u) + "," + json_str(sum) + "," + json_str(al) + "]";
    };
    for (auto& c : COMMANDS) if (std::string(c.name) != "detach") add(c.name, c.usage, c.summary, c.aliases);
    if (auto al = cfg.find("alias"); al != cfg.end()) for (auto& [k, v] : al->second) if (!v.empty()) add(k, "", "alias: " + perform_show(v), "");
    return o + "]}";
}

std::vector<std::string> Core::web_snapshot() {
    if (locked) return {lock_json()};  // the rest once it's unlocked
    std::vector<std::string> v = {web_theme(), std::string("{\"t\":\"ss\",\"on\":") + (saver.empty() ? "false}" : "true}")};
    for (auto& b : bufs) v.push_back(web_buf(b.get(), true));
    v.push_back(web_order());
    v.push_back(web_cmds());
    v.push_back(web_keys());
    v.push_back(web_stat());
    v.push_back("{\"t\":\"active\",\"buf\":" + num(active->id) + "}");
    auto lines = [&](Buffer* b) { v.push_back(web_lines(b, "lines", b->lines.size() - std::min(b->lines.size(), PAGE), b->lines.size())); };
    lines(active);
    for (auto& b : bufs) if (b.get() != active) lines(b.get());
    std::string hist;  // each tab's last typed lines, for Up: the whole set, so none is left from before a restart
    for (auto& b : bufs) {
        std::string ls;
        for (size_t n = b->sent.size(), i = n > 50 ? n - 50 : 0; i < n; i++)
            if (b->sent[i].size() <= 4096) ls += (ls.empty() ? "" : ",") + json_str(b->sent[i]);  // a huge paste stays behind
        if (!ls.empty()) hist += (hist.empty() ? "\"" : ",\"") + num(b->id) + "\":[" + ls + "]";
    }
    v.push_back("{\"t\":\"hist\",\"tabs\":{" + hist + "}}");
    v.push_back("{\"t\":\"update\",\"ver\":" + json_str(update_ver) + "}");
    v.push_back(std::string("{\"t\":\"ps\",\"on\":") + (on("general", "power_save") ? "true}" : "false}"));  // the leaf
    return v;
}

std::string Core::ask_infos() const {
    std::string o;
    for (auto& l : ask_info) o += (o.empty() ? "" : ",") + json_str(l);
    return o;
}
// the group a [general] key is shown under: iSekur's own when it has the key (so the window reads the same), else the board's
static std::string desk_group(const Key& k) {
    static const std::map<std::string, const char*> G = {
        {"nick", "Identity"}, {"altnick", "Identity"}, {"keep_nick", "Identity"}, {"user", "Identity"}, {"realname", "Identity"},
        {"theme", "Look"}, {"theme_dir", "Look"}, {"colors", "Look"}, {"own_nick_color", "Look"}, {"timestamp", "Look"}, {"timestamp_align", "Look"}, {"timestamp_hover", "Look"},
        {"nick_width", "Look"}, {"typing_effect", "Look"}, {"avatars", "Look"}, {"avatar_url", "Look"}, {"scrollback", "Look"}, {"tab_bar_position", "Look"}, {"tab_bar_width", "Look"}, {"tab_numbers", "Look"}, {"nicklist_side", "Look"}, {"nicklist_width", "Look"},
        {"statusbar", "Look"}, {"cpu_levels", "Look"}, {"mem_levels", "Look"}, {"input_prompt", "Look"}, {"mouse", "Look"}, {"cursor", "Look"}, {"web_font", "Look"}, {"web_font_size", "Look"}, {"web_tree_width", "Look"},
        {"quit_message", "Messages"}, {"part_message", "Messages"}, {"ctcp_version", "Messages"}, {"ctcp_time", "Messages"}, {"ctcp_ping", "Messages"}, {"send_typing", "Messages"},
        {"complete_suffix", "Messages"}, {"paste_confirm", "Messages"},
        {"join_filter", "Channels"}, {"log_keep", "Logs"}, {"lock_idle", "Security"},
        {"web_tree_lines", "Look"}, {"web_tab_icons", "Look"}, {"web_tree_autohide", "Look"}, {"web_unread_badge", "Look"}, {"web_compact", "Look"}, {"web_nick_grouping", "Look"}, {"mobile_gestures", "Look"}, {"show_guide", "Look"}, {"banner_mono", "Look"},
        {"hilight_window", "Messages"}, {"bell_notifications", "Messages"}, {"activity", "Messages"}, {"snotice_format", "Messages"}, {"e2e_effect", "Channels"}};
    auto it = G.find(k.key);
    return it == G.end() ? k.group : it->second;
}
static int key_pos(const std::string& key) {  // where iSekur lists it in its group; the board's own keys after
    static const std::vector<std::string> O = {"sasl_fail_disconnect", "nick", "altnick", "keep_nick", "user", "realname", "theme", "theme_dir", "colors", "own_nick_color", "timestamp", "timestamp_align", "timestamp_hover",
        "nick_width", "typing_effect", "avatars", "avatar_url", "scrollback", "tab_bar_position", "tab_bar_width", "tab_numbers", "nicklist_side", "nicklist_width", "statusbar", "cpu_levels", "mem_levels", "input_prompt", "mouse", "cursor", "web_font", "web_font_size",
        "web_tree_lines", "web_tab_icons", "web_tree_autohide", "web_tree_width", "web_unread_badge", "web_compact", "web_nick_grouping", "mobile_gestures", "banner_mono", "show_guide", "hilight_window", "bell_notifications", "activity", "snotice_format", "paste_confirm", "complete_suffix", "send_typing",
        "quit_message", "part_message", "ctcp_version", "ctcp_time", "ctcp_ping", "join_filter", "e2e_effect", "log_keep", "lock_idle"};
    auto it = std::find(O.begin(), O.end(), key);
    return it == O.end() ? 1000 : (int)(it - O.begin());
}
static int group_rank(const std::string& g) {  // iSekur's order; the board's own groups after
    static const char* O[] = {"Login", "Identity", "Look", "Messages", "Channels", "Logs", "Network", "Files", "Security", "Session", "Updates"};
    for (int i = 0; i < 11; i++) if (g == O[i]) return i;
    return 11;
}

static std::string desk_server_group(const Key& k) {
    std::string g = k.key;
    if (g == "hilight_words" || g == "notify" || g == "ignore" || g == "mute" || g == "hilight_window") return "Messages";
    if (g == "history_fetch" || g == "e2e_keys" || g == "autojoin") return "Channels";
    if (g == "pre_away") return "Network";
    return k.group;
}
static int server_rank(const std::string& g) {
    static const char* O[] = {"Connection", "Login", "On connect", "Identity", "Look", "Messages", "Channels", "Logs", "Network", "Files"};
    for (int i = 0; i < 10; i++) if (g == O[i]) return i;
    return 10;
}

std::vector<SetRow> Core::setting_rows() {
    std::vector<SetRow> out;
    auto row = [&](const std::string& sec, const Key& k, const std::string& cat, const std::string& head) {
        auto s = cfg.find(sec);
        std::string v;
        if (s != cfg.end()) if (auto i = s->second.find(k.key); i != s->second.end()) v = i->second;
        if (k.secret && !v.empty()) v = "\x01";  // only that it's set
        bool wifi = k.choices && std::string(k.choices) == "wifi";  // the picker: nothing kept (Close sends "" back), the network it is on as the default
        SetRow r{sec, k.key, wifi ? "" : v, wifi ? cfg["wifi"]["ssid"] : k.def, cat, head, k.help, k.secret, {}};
        if (wifi) {
            if (!r.def.empty()) r.choices.push_back(r.def);
            r.choices.push_back("(scan)");
            for (auto& w : wifi_seen) if (w.ssid != r.def) r.choices.push_back(w.ssid);
        } else if (k.choices) r.choices = std::string(k.choices) == "theme" ? theme_names() : split(k.choices, ' ');
        out.push_back(std::move(r));
    };
    std::vector<const Key*> gen;
    for (auto& k : KEYS) if (std::string(k.sec) == "general") gen.push_back(&k);
    std::stable_sort(gen.begin(), gen.end(), [](const Key* a, const Key* b) { return std::make_pair(group_rank(desk_group(*a)), key_pos(a->key)) < std::make_pair(group_rank(desk_group(*b)), key_pos(b->key)); });
    for (auto* k : gen) row(k->sec, *k, "general/" + desk_group(*k), desk_group(*k));
    for (auto& k : KEYS) if (std::string(k.sec) != "server" && std::string(k.sec) != "general") row(k.sec, k, k.sec, k.group);
    std::vector<const Key*> srv;
    for (auto& k : KEYS) if (std::string(k.sec) == "server") srv.push_back(&k);
    std::stable_sort(srv.begin(), srv.end(), [](const Key* a, const Key* b) { return server_rank(desk_server_group(*a)) < server_rank(desk_server_group(*b)); });
    for (auto& s : servers)
        for (auto* k : srv) row("server." + s->name, *k, "server." + s->name + "/" + desk_server_group(*k), "⇢ " + s->name + " · " + desk_server_group(*k));
    return out;
}

static std::string settings_json(Core& c) {
    std::string o = "{\"t\":\"settings\",\"list\":[";
    for (auto& r : c.setting_rows()) {
        o += std::string(o.back() == '[' ? "" : ",") + "[" + json_str(r.sec) + "," + json_str(r.key) + "," + json_str(r.val) + "," + json_str(r.def) + ",0," + (r.secret ? "1" : "0") + ",[";
        for (auto& x : r.choices) o += std::string(o.back() == '[' ? "" : ",") + json_str(x);
        o += "]," + json_str(r.cat) + "," + json_str(r.head) + ",0,\"\",\"\"," + json_str(r.help) + "]";
    }
    return o;
}

std::string Core::web_settings() { return settings_json(*this) + "],\"poll\":0,\"err\":\"\"}"; }

std::vector<std::string> Core::web_input(const std::string& json) {
    auto m = json_flat(json);
    const std::string& t = m["t"];
    if (t == "ping") return {"{\"t\":\"pong\"}"};
    if (t == "wake") { poke(!m["move"].empty()); return {}; }
    if (t == "ssize") { web_w = std::clamp(atoi(m["w"].c_str()), 1, 250), web_h = std::clamp(atoi(m["h"].c_str()), 1, 80), web_full = true; return {}; }
    if (locked) {  // only the password: nothing else of the session goes in or out
        if (t == "unlock") unlock(m["pass"]);
        else if (t == "saver" && saver.empty()) saver_start(opt("screensaver", "saver"));  // Esc on the bare box
        return {};
    }
    Buffer* b = by_id(atoi(m["buf"].c_str()));
    if (!b) return {};
    if (t == "sent") {  // typed on the input line, for every Up; the page that sent it knows its own by "from"
        size_t n = b->sent.size();
        std::string last = n ? b->sent.back() : "";
        keep_sent(b, m["text"]);
        if (cast && m["text"].size() <= 4096 && !b->sent.empty() && b->sent.back() == m["text"] && b->sent.back() != last)
            cast("{\"t\":\"sent\",\"buf\":" + num(b->id) + ",\"x\":" + json_str(m["text"]) + ",\"from\":" + json_str(m["from"]) + "}");
    } else if (t == "input") poke(), from_web = true, user_exec(b, m["text"]), from_web = false;
    else if (t == "lock") { if (lock_on()) set_lock(true); else print(b, LK::INFO, "No lock password yet: /lock sets one and locks"); }  // Alt+S
    else if (t == "fold") fold(b);
    else if (t == "bans") {  // the ban window: the list (mode b, e, I or q), or an add or a lift in it
        char mode = m["mode"].empty() ? 'b' : m["mode"][0];
        if (m["op"] == "add" || m["op"] == "del") ban_edit(b, mode, m["op"] == "add", m["mask"]);
        else ban_list(b, mode);
    }
    else if (t == "font") {  // Alt+[ / Alt+] in the webchat: web_font_size a step
        int was = atoi((opt("general", "web_font_size").empty() ? theme.lay("font_size", "") : opt("general", "web_font_size")).c_str());
        if (was < 8 || was > 40) was = 16;
        cfg["general"]["web_font_size"] = std::to_string(std::clamp(was + (m["d"] == "-1" ? -1 : 1), 8, 40)), save = true;  // as iSekur's
        if (cast) cast(web_theme());
    }
    else if (t == "focus") { if (m["pick"] == "1" && b != active) select(b); }
    else if (t == "read" || t == "seen") { if (b->activity || b->unread) b->activity = b->unread = 0, changed(b); mark_read(b); }
    else if (t == "typing") typed(b, m["text"]);
    else if (t == "readall") mark_all_read();
    else if (t == "theme") {  // the picker's live preview: not saved
        if (load_theme(m["name"], theme)) { ver++; if (cast) cast(web_theme()); }
    } else if (t == "theme_cat") {  // the picker opened: what is known now, the catalog's list when it comes
        theme_catalog([](bool) {});
        return {web_themecat()};
    } else if ((t == "theme_install" || t == "theme_update" || t == "theme_remove") && !m["name"].empty())
        from_web = true, theme_cmd(b, t.substr(6) + " " + m["name"]), from_web = false; else if (t == "more") {  // scrolled to the top
        long long end = atoll(m["before"].c_str()) - (b->added - (long long)b->lines.size());
        size_t to = (size_t)std::clamp(end, 0LL, (long long)b->lines.size());
        return {web_lines(b, "older", to > PAGE ? to - PAGE : 0, to)};
    } else if (t == "settings") return {settings_json(*this) + "],\"poll\":" + (m.count("poll") ? "1" : "0") + ",\"err\":\"\"}"};
    else if (t == "about") {  // the About dialog: the banner (its first 6 lines), then the text; typed: the lines the page types out
        std::vector<int> typed;
        std::string o = "{\"t\":\"about\",\"lines\":[";
        for (auto& l : about_lines(true, &typed)) o += std::string(o.back() == '[' ? "" : ",") + json_str(l);
        o += "],\"typed\":[";
        for (int i : typed) o += std::string(o.back() == '[' ? "" : ",") + std::to_string(i);
        return {o + "]}"};
    }
    else if (t == "emoji") {  // ":smi" completion: [name, emoji] rows, asked for the first time one is typed
        std::string o = "{\"t\":\"emoji\",\"list\":[";
        emoji_each([&](std::string_view k, std::string_view e) { o += std::string(o.back() == '[' ? "" : ",") + "[\"" + std::string(k) + "\",\"" + std::string(e) + "\"]"; });
        return {o + "]}"};
    }
    else if (t == "args") {  // completion: the names for a command's next word (networks, aliases...), asked for once per word
        std::string o = "{\"t\":\"args\",\"key\":" + json_str(m["key"]) + ",\"list\":[";
        std::vector<std::string> before;
        for (auto& w : split(m["before"], ' ')) if (!w.empty()) before.push_back(w);
        for (auto& [n, note] : arg_names(b, m["cmd"], before)) o += std::string(o.back() == '[' ? "" : ",") + "[" + json_str(n) + "," + json_str(note) + "]";
        return {o + "]}"};
    }
    else if (t == "plugins") return {plugins_json(b)};
    else if (t == "logs" || t == "logread" || t == "logfind" || t == "logrm") return web_logs(t, m, b);
    else if (t == "menu") {  // the right-click nick (or, without one, tab) menu, for this browser only
        std::string n = m["nick"], o;
        for (auto& [l, cmd] : n.empty() ? tab_menu(b) : nick_menu(b, n)) o += std::string(o.empty() ? "" : ",") + "[" + json_str(l) + "," + json_str(cmd) + "]";
        return {"{\"t\":\"menu\",\"nick\":" + json_str(!n.empty() ? n : b->type == BT::STATUS && b->srv ? b->srv->name : b->name) + ",\"items\":[" + o + "]}"};
    }
    return {};
}

// tabs that changed (nick lists, activity), once each however much happened
void Core::web_flush() {
    for (auto& b : bufs) {
        bool all = b->web_nicks || b->web_nk.size() > 20 + b->nicks.size() / 2;
        if (cast && (b->web_dirty || all)) cast(web_buf(b.get(), all));
        if (cast && !all && !b->web_nk.empty()) {  // who came, left or changed: a big channel's whole list is tens of KB
            std::string set, del;
            for (auto& k : b->web_nk)
                if (auto it = b->nicks.find(k); it != b->nicks.end()) set += (set.empty() ? "" : ",") + web_nick(b->srv, k, it->second);
                else del += (del.empty() ? "" : ",") + json_str(k);
            cast("{\"t\":\"nk\",\"id\":" + num(b->id) + ",\"set\":[" + set + "],\"del\":[" + del + "]}");
        }
        b->web_dirty = b->web_nicks = false, b->web_nk.clear();
    }
    if (!cast) { last_stat.clear(); return; }
    if (long long now = now_ms(); !last_stat.empty() && now - stat_at < 1000) return;
    else stat_at = now;
    if (std::string s = web_stat(); s != last_stat) cast(s), last_stat = s;
}

// the webchat's right-click menus: iSekur's chanops.cpp nick_menu and tab_menu, with the board's commands.
// "" label: a separator; a command ending in ' ' or ':' goes to the input line; "?question\n/command" asks first
static bool rank(const Server* s, const std::string& prefix, char at_least) {  // "~&@%+": at least this one
    static const std::string R = "~&@%+";
    size_t want = R.find(at_least);
    for (char c : prefix) if (R.find(c) != std::string::npos && R.find(c) <= want) return true;
    return s->umodes.find('o') != std::string::npos && at_least != '+';  // an IRC operator: some servers let them
}
std::vector<std::pair<std::string, std::string>> Core::nick_menu(Buffer* b, const std::string& nick) {
    std::vector<std::pair<std::string, std::string>> m;
    Server* s = b->srv;
    if (!s) return m;
    auto add = [&](const std::string& l, const std::string& cmd) { m.push_back({l, cmd}); };
    auto me = b->nicks.find(irc_lower(s->nick));
    std::string my = me == b->nicks.end() ? "" : me->second.prefix;
    bool chan = b->type == BT::CHANNEL && b->joined, op = chan && rank(s, my, '@'), half = chan && rank(s, my, '%');
    if (nick.find(' ') != std::string::npos) {  // "a b c": the nick list's selection, all at once
        auto who = split(nick, ' ');
        std::string list, mention, kicks, kbs;
        for (auto& n : who) if (!n.empty()) list += " " + n, mention += (mention.empty() ? "" : ", ") + n, kicks += "\n/kick " + n, kbs += "\n/kickban " + n;
        std::string many = std::to_string(who.size()) + " users";
        add("Mention", mention + ": ");
        if (!half) return m;
        add("", "");
        if (op) add("Op", "/op" + list), add("Deop", "/deop" + list);
        add("Voice", "/voice" + list), add("Devoice", "/devoice" + list);
        add("Kick...", "?Kick " + many + " from " + b->name + "?" + kicks);
        if (op) add("Kickban...", "?Kick and ban " + many + " from " + b->name + "?" + kbs);
        return m;
    }
    add("Query", "/query " + nick), add("Whois", "/whois " + nick), add("Mention", nick + ": ");
    add("", ""), add("CTCP Version", "/ctcp " + nick + " VERSION"), add("CTCP Ping", "/ctcp " + nick + " PING"), add("CTCP Time", "/ctcp " + nick + " TIME");
    bool ign = false;
    ign |= s->blocked.count(irc_lower(nick)) > 0;
    for (auto& e : split(opt("server." + s->name, "ignore"), ' ')) ign |= irc_lower(e) == irc_lower(nick + "!*@*");
    add("", ""), add(ign ? "Unignore" : "Ignore", (ign ? "/unignore " : "/ignore ") + nick);
    if (half) {
        auto them = b->nicks.find(irc_lower(nick));
        std::string their = them == b->nicks.end() ? "" : them->second.prefix;
        add("", "");
        if (op) add(their.find('@') != std::string::npos ? "Deop" : "Op", (their.find('@') != std::string::npos ? "/deop " : "/op ") + nick);
        add(their.find('+') != std::string::npos ? "Devoice" : "Voice", (their.find('+') != std::string::npos ? "/devoice " : "/voice ") + nick);
        add("Kick", "/kick " + nick), add("Kick with reason...", "/kick " + nick + " ");
        if (op) add("Kickban", "/kickban " + nick), add("Ban 10 minutes", "/tempban " + nick + " 10");
    }
    if (on("pmguard", "enabled") && s->nick != nick && nick.find_first_of(".*") == std::string::npos) {
        std::string l = irc_lower(nick), a = " " + opt("server." + s->name, "pm_allowed") + " ";
        if (opt("server." + s->name, "pm_allowed").empty()) a = " " + opt("pmguard", "allowed") + " ";
        bool yes = false;
        for (auto& x : split(a, ' ')) yes |= irc_lower(x) == l;
        add("", ""), add(yes ? "Remove from PM list" : "Allow PMs", (yes ? "/pmguard deny " : "/pmguard allow ") + nick);
    }
    if (s->umodes.find('o') != std::string::npos) {  // an IRC operator
        add("", ""), add("Kill...", "/kill " + nick + " ");
        auto them = b->nicks.find(irc_lower(nick));
        std::string host = b->name == "*snotices" ? "@" + snote_host(b, nick) : them == b->nicks.end() ? "" : them->second.host;
        if (size_t at = host.find('@'); at != std::string::npos && at + 1 < host.size()) add("G-line 1 day...", "/gline *@" + host.substr(at + 1) + " 1d ");
    }
    return m;
}
std::vector<std::pair<std::string, std::string>> Core::tab_menu(Buffer* b) {
    std::vector<std::pair<std::string, std::string>> m;
    Server* s = b->srv;
    if (b->type == BT::STATUS && !s) {  // the console tab: it never closes
        m = {{"Clear", "/clear"}, {"", ""}, {"Servers", "/servers"}, {"Keys", "/keys"}};
        if (console_tabs()) m.insert(m.begin() + 1, {b->collapsed ? "Show its tabs" : "Hide its tabs", "/fold"});
        if (lock_on()) m.push_back({"", ""}), m.push_back({"Lock", "/lock"});
        return m;
    }
    std::string sec = s ? "server." + s->name : "";
    if (b->type == BT::STATUS) {  // a network's tab
        bool up = s->state != SS::DISCONNECTED, ac = on(sec, "autoconnect");
        // Stop reconnecting: while it's connecting, or down and about to try again (/reconnect is then: now)
        if (up || s->want) m.push_back({"Reconnect", "/reconnect"}), m.push_back({s->state == SS::CONNECTED ? "Disconnect" : "Stop reconnecting", "/disconnect"});
        else m.push_back({"Connect", "/connect"});
        m.push_back({b->collapsed ? "Show its channels" : "Hide its channels", "/fold"});
        m.push_back({ac ? "Don't connect at startup" : "Connect at startup", ac ? "/autoconnect off" : "/autoconnect on"});
        m.push_back({"", ""});
        m.push_back({"Rename server...", "/server rename " + s->name + " "});
        m.push_back({"Delete server...", "?Delete " + s->name + ": disconnect, close its tabs and remove it from the settings?\n/server del " + s->name});
        return m;
    }
    if (b->type == BT::QUERY && !b->name.empty() && b->name[0] == '*') {  // the board's own tabs (*channels, *snotices, *raw): no nick behind them
        if (b->name == "*channels") m.push_back({"Refresh list", "/list"});
        else m.push_back({"Clear", "/clear"});
        if (b->name == "*snotices") {
            bool f = on("general", "snotice_format");
            m.push_back({f ? "Turn off colors, bold and italics" : "Turn on colors, bold and italics", f ? "/set snotice_format off" : "/set snotice_format on"});
        }
        m.push_back({"", ""}), m.push_back({"Close", "/close"});
        return m;
    }
    if (b->type == BT::QUERY) {  // a private chat: the nick's menu (bar Query, Mention), then the tab's own
        for (auto& it : nick_menu(b, b->name))
            if (it.first != "Query" && it.first != "Mention" && !(m.empty() && it.first.empty())) m.push_back(it);
        m.push_back({"", ""});
        m.push_back({e2e_on(b) ? "Turn off E2E" : "Turn on E2E...", e2e_on(b) ? "/e2e off " + b->name : "/e2e " + b->name + " "});
        m.push_back({"Clear", "/clear"}), m.push_back({"", ""}), m.push_back({"Close", "/close"});
        return m;
    }
    if (b->type != BT::CHANNEL) return m;
    bool in_aj = false;
    for (auto& e : split(opt(sec, "autojoin"), ',')) { std::string r = e; in_aj |= irc_lower(word(r)) == irc_lower(b->name); }
    // one item, stepping off -> all -> smart -> off: the menu keeps its length
    m.push_back(b->quiet == 's' ? std::make_pair("Quiet mode off", "/quiet off") : b->quiet ? std::make_pair("Quiet mode smart", "/quiet smart") : std::make_pair("Quiet mode on", "/quiet all"));
    m.push_back({b->muted ? "Unmute channel" : "Mute channel", b->muted ? "/mute off" : "/mute on"});
    m.push_back({"Clear", "/clear"});
    m.push_back({e2e_on(b) ? "Turn off E2E" : "Turn on E2E...", e2e_on(b) ? "/e2e off " + b->name : "/e2e " + b->name + " "});
    if (b->joined) m.push_back({"Ban list", "/bans"});
    m.push_back({in_aj ? "Remove from autojoin" : "Add to autojoin", in_aj ? "/autojoin del" : "/autojoin add"});
    m.push_back({"", ""});
    m.push_back({"Close", b->joined ? "?Leave " + b->name + " and close its tab?\n/close" : "/close"});
    return m;
}

// /statusbar: its items (up cpu mem temp lag) for s, each with the color of its level (cpu_levels, mem_levels; -1: none)
std::vector<std::pair<std::string, Style>> Core::bar_items(Server* s) {
    std::vector<std::pair<std::string, Style>> v;
    for (auto& it : split(opt("general", "statusbar"), ' ')) {
        std::string x;
        if (it == "lag") { if (s) x = "lag:" + (s->lag_ms < 1000 ? std::to_string(s->lag_ms) + "ms" : std::to_string(s->lag_ms / 1000) + "s"); }
        else if (!it.empty() && bar_part) x = bar_part(it);  // cpu and mem end in \t and their percent
        if (x.empty()) continue;
        Style st;
        if (size_t tab = x.find('\t'); tab != std::string::npos) {
            int l[3], pct = atoi(x.c_str() + tab + 1);
            bool mem = x.rfind("free:", 0) == 0;
            if (sscanf(opt("general", mem ? "mem_levels" : "cpu_levels").c_str(), "%d %d %d", &l[0], &l[1], &l[2]) != 3) l[0] = mem ? 70 : 50, l[1] = mem ? 85 : 75, l[2] = mem ? 95 : 90;
            int lv = pct >= l[2] ? 3 : pct >= l[1] ? 2 : pct >= l[0] ? 1 : 0;
            static const char* K[] = {"", "status_warn", "status_high", "status_crit"};
            static const RGB D[] = {-1, 0xe5e510, 0xff8700, 0xcd3131};  // a theme without them: yellow, orange, red
            if (lv) st.fg = theme.el.count(K[lv]) ? theme.get(K[lv]).fg : D[lv], st.attr = theme.el.count(K[lv]) ? theme.get(K[lv]).attr : 0;
            x.resize(tab);
        }
        v.push_back({x, st});
    }
    return v;
}
