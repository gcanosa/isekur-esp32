// The terminal screen over SSH: topic, tabs, chat, nick list, status and input line, in the theme's colors.
// It draws into a grid of cells and sends only what changed.
#include "irc.h"
#include <set>
#include <cmath>
#include <algorithm>
#include <climits>
#include <cstdio>
#include <cstring>
#include <utility>

static std::string clean(const std::string& s) {  // one line without control characters: nothing typed or received reaches the terminal as an escape
    std::string o;
    for (size_t i = 0; i < s.size();)
        if (uint32_t c = utf8_next(s, i); c >= 0x20 && (c < 0x7f || c > 0x9f)) utf8_put(o, c);
    return o;
}
static Style over(Style a, const Style& under) { if (a.fg < 0) a.fg = under.fg; if (a.bg < 0) a.bg = under.bg; return a; }

// alternate screen, bracketed paste; and all of it undone
// a tab's name as iSekur shows it: the home tab is CMD, a network's tab the name you gave it or its own
static std::string buf_label(const Core& c, const Buffer* b) {
    if (b->type == BT::STATUS && !b->srv) return "CMD";
    return b->type == BT::STATUS ? c.net_label(b->srv) : b->name;
}
std::string Tui::enter() { return "\x1b[?1049h\x1b[?2004h\x1b[2J"; }
std::string Tui::leave() { return "\x1b[0m\x1b[?2004l\x1b[?1000l\x1b[?1006l\x1b[0 q\x1b[?25h\x1b[?1049l"; }
std::string Tui::lay(const char* k, const char* def) const {
    std::string v = c.opt("general", k);
    return v.empty() ? c.theme.lay(k, def) : v;
}
// a paste's line break, kept in the input line until Enter (paste_confirm). ponytail: a pasted text with this very character splits there too
static const char PASTE_NL[] = "\u2424";
static std::string recalled(std::string l) {  // a Buffer::sent line on the input line: a paste's line breaks wait there as ↵
    for (size_t at; (at = l.find('\n')) != std::string::npos;) l.replace(at, 1, PASTE_NL);
    return l;
}

void Tui::resize(int cols, int rows) {
    w = std::clamp(cols, 20, 300), h = std::clamp(rows, 6, 120);  // whatever the client says
    stale = true;
}

// ---- drawing -------------------------------------------------------------------
int Tui::put(int x, int y, int x1, const std::string& s, Style st) {
    mirc_walk(s, st, [&](uint32_t cp, const Style& a) {
        int cw = cp_width(cp);
        if ((cp >= 0x7f && cp <= 0x9f) || !cw || x + cw > x1) return;  // C1 controls: never to the terminal. ponytail: combining marks are dropped
        g[y * w + x] = {cp, a};
        if (cw == 2) g[y * w + x + 1] = {0, a};  // the other half
        x += cw;
    });
    return x;
}
void Tui::fill(int x, int y, int x1, Style st) { for (; x < x1; x++) g[y * w + x] = {' ', st}; }

static std::string rank_name(const std::string& prefix) {  // [layout] nicklist_groups; the webchat's GROUPS is a copy
    switch (prefix.empty() ? 0 : prefix[0]) {
    case 0: return "Users";
    case '~': return "Owners";
    case '&': return "Admins";
    case '@': return "Operators";
    case '%': return "Half-operators";
    case '+': return "Voiced";
    default: return prefix.substr(0, 1);
    }
}

// ---- a line's rows: a whois, /help. A wide character is two cells, its second with ch 0 ---------------------
using Row = std::vector<Cell>;
static double contrast(RGB a, RGB b) {
    auto lum = [](RGB c) {
        auto lin = [](int v) { double x = v / 255.0; return x <= 0.03928 ? x / 12.92 : std::pow((x + 0.055) / 1.055, 2.4); };
        return 0.2126 * lin(c >> 16 & 255) + 0.7152 * lin(c >> 8 & 255) + 0.0722 * lin(c & 255) + 0.05;
    };
    double x = lum(a), y = lum(b);
    return x > y ? x / y : y / x;
}
// c, or if it doesn't read on bg (4.5:1), c toward black or white until it does (the webchat's readOn)
RGB readable(RGB c, RGB bg) {
    if (c < 0 || bg < 0 || contrast(c, bg) >= 4.5) return c;
    RGB to = contrast(0x000000, bg) > contrast(0xffffff, bg) ? 0x000000 : 0xffffff, out = c;
    for (double k = 0.05; contrast(out, bg) < 4.5 && k <= 1.0; k += 0.05) {
        auto mix = [&](int sh) { int a = c >> sh & 255, b = to >> sh & 255; return (int)std::lround(a + (b - a) * k) << sh; };
        out = mix(16) | mix(8) | mix(0);
    }
    return out;
}
static void cells(Row& r, const std::string& s, Style st) {
    mirc_walk(s, st, [&](uint32_t cp, const Style& a) {
        int cw = cp_width(cp);
        if ((cp >= 0x7f && cp <= 0x9f) || !cw) return;  // C1 controls: never to the terminal
        r.push_back({cp, a});
        if (cw == 2) r.push_back({0, a});
    });
}
static void clip(Row& r, size_t w) {
    if (r.size() <= w) return;
    r.resize(std::max<size_t>(w, 1));
    if (cp_width(r.back().ch) == 2) r.pop_back();  // a wide one cut in half
    if (!r.empty()) r.back().ch = r.back().ch ? 0x2026 : 0;
}
// how many of a row's cells from i on fit in room, broken at a space if there is one (not before cell `from`)
static size_t fit(const Row& v, size_t i, int room, size_t from = 0) {
    size_t j = std::min(v.size(), i + (size_t)std::max(room, 1)), sp = 0;
    if (j == v.size() || v[j].ch == ' ') return j;
    for (size_t k = i; k < j; k++) if (v[k].ch == ' ' && k >= from) sp = k;
    if (sp > i) return sp + 1;
    if (!v[j].ch && j > i + 1) j--;  // not through a wide one
    return j;
}

// a whois in the wording of a theme with [formats] whois (irssi, bitchx, mirc...). starts: which rows aren't the rest of a long one
static std::vector<Row> whois_own_rows(const std::string& f, const std::string& block, int avail, Style info, Style def, std::vector<bool>& starts) {
    std::vector<Row> out;
    for (auto t : whois_own(f, block)) {
        Row row, lead;
        size_t h = t.find('\v');
        if (h != std::string::npos) cells(lead, t.substr(0, h), info), t.erase(h, 1);
        cells(row, t, info);
        int hang = (int)lead.size();
        if (avail - hang < 16) hang = std::min(2, avail / 4);
        for (size_t i = 0; i < row.size();) {
            Row r(i ? (size_t)hang : 0, Cell{' ', def});
            size_t j = fit(row, i, avail - (i ? hang : 0), lead.size());  // "***" doesn't stay alone on a row
            r.insert(r.end(), row.begin() + (long)i, row.begin() + (long)j);
            out.push_back(r), starts.push_back(!i);
            for (i = j; i < row.size() && row[i].ch == ' ';) i++;
        }
    }
    return out;
}

// a whois (whois_text): its frame as wide as the room (72 at most), the nick in its color, dim labels, and a value too long for
// its row goes on under itself, inside the frame (a narrow screen has no label column: the value follows its label). The webchat's whoisEl draws the same as a card
static std::vector<Row> whois_rows(const Theme& T, const std::string& block, int avail, Style body, const std::function<RGB(const std::string&)>& nick_color) {
    const Style dim = over(T.get("timestamp"), body);
    auto col = [&](RGB fg) { Style s = body; if (fg >= 0) s.fg = readable(fg, body.bg); return s; };
    const int W = std::min(avail, 72), lw = (int)WHOIS_LABEL;
    const bool narrow = W < 36;
    std::vector<Row> out;
    std::string label;  // whose value it is: a row without one goes on with the last one's
    for (auto& t : split(block, '\n')) {
        Row r;
        bool top = t.rfind("╭─ ", 0) == 0;
        if (top || t.rfind("╰", 0) == 0) {
            if (top) {
                std::string nick = t.substr(strlen("╭─ "));
                nick = nick.substr(0, nick.find(' '));
                Style ns = col(nick_color(nick));
                ns.attr |= A_BOLD;
                cells(r, "╭─ ", dim), cells(r, nick, ns);
                if (!strcmp(whois_key(block), "whowas"))  // not who has the nick now: said in the warning color
                    cells(r, " ─ ", dim), cells(r, "whowas", col(T.el.count("status_warn") ? T.get("status_warn").fg : 0xe6a23c));
                clip(r, (size_t)std::max(4, W - 3)), cells(r, " ", dim);
            } else cells(r, "╰", dim);
            while ((int)r.size() < W) r.push_back({U'─', dim});
            out.push_back(r);
            continue;
        }
        t = t.substr(std::min(t.size(), strlen("│ ")));
        std::string lab = t.substr(0, WHOIS_LABEL), v = t.size() > WHOIS_LABEL ? t.substr(WHOIS_LABEL) : "";
        if (lab.find_first_not_of(' ') != std::string::npos) label = lab.substr(0, lab.find_last_not_of(' ') + 1);
        Row val;
        if (label == "Channels") {
            Style ls = col(T.get("link", "info").fg);
            for (auto& ch : split(v, ' ')) {
                if (ch.empty()) continue;
                size_t k = 0;  // "@#chan", "@&local", "&local": the marks before the name
                while (k + 1 < ch.size() && strchr("~&@%+!", ch[k]) && strchr("~&@%+!#", ch[k + 1])) k++;
                if (!val.empty()) cells(val, "  ", body);
                if (k) cells(val, ch.substr(0, k), col(T.get(ch[0] == '+' ? "nicklist_voice" : "nicklist_op", "nicklist").fg));
                cells(val, ch.substr(k), ls);
            }
        } else if (label == "Server") {
            size_t e = std::min(v.size(), v.find("  "));
            cells(val, v.substr(0, e), body), cells(val, v.substr(e), dim);
        } else {
            cells(val, v, body);
            if (label == "Status")  // ✓ in green, or the warning color for what gives power: an operator
                for (size_t k = 0; k + 2 < val.size(); k++)
                    if (val[k].ch == U'✓') {
                        std::string w;
                        for (size_t j = k + 2; j < val.size() && val[j].ch != ' '; j++) utf8_put(w, val[j].ch);
                        bool good = w == "Secure" || w == "Logged" || w == "Registered" || w == "Bot";
                        val[k].st = col(good ? T.get("join").fg : T.el.count("status_warn") ? T.get("status_warn").fg : 0xe6a23c);
                    }
        }
        size_t i = 0;
        do {
            Row lead;
            cells(lead, i || lab.find_first_not_of(' ') == std::string::npos ? "" : narrow ? label + " " : label, dim);
            while ((int)lead.size() < (narrow ? 2 : lw)) lead.push_back({' ', body});
            size_t j = val.empty() ? 0 : fit(val, i, std::max(8, W - 2 - (int)lead.size()));
            r.clear();
            cells(r, "│ ", dim);
            r.insert(r.end(), lead.begin(), lead.end());
            r.insert(r.end(), val.begin() + (long)i, val.begin() + (long)j);
            out.push_back(r);
            for (i = j; i < val.size() && val[i].ch == ' ';) i++;
        } while (i < val.size());
    }
    return out;
}

// /help's block (Core::help_cmd): commands in the theme's link color, what they take dim, headings bold; a row's rest goes on under
// its text, a second column under itself. The webchat's helpEl draws the same
static std::vector<Row> help_rows(const Theme& T, const std::string& block, int avail, Style body) {
    const Style dim = over(T.get("timestamp"), body);
    Style cmd = body;
    if (RGB l = T.get("link", "info").fg; l >= 0) cmd.fg = readable(l, body.bg);
    auto add = [&](Row& r, const std::string& t) {
        cells(r, t, body);
        for (auto& x : r) {
            if (x.st.attr & A_UNDER) x.st.attr = body.attr | A_BOLD;
            else if (x.st.attr & A_ITALIC) x.st = dim;
            else if (x.st.attr & A_BOLD) x.st = cmd;
        }
    };
    auto rows = split(block, '\n');
    int col = 0;
    for (auto& t : rows)
        if (size_t k = t.find('\t'); k != std::string::npos) { Row r; add(r, t.substr(0, k)), col = std::max(col, (int)r.size() + 2); }
    col = std::min(col, avail / 2);
    std::vector<Row> out;
    for (auto& t : rows) {
        Row lead, v;
        size_t k = t.find('\t');
        add(v, k == std::string::npos ? t : t.substr(k + 1));
        int hang = col;
        if (k == std::string::npos) {
            hang = 0;
            while (hang < (int)v.size() && v[(size_t)hang].ch == ' ') hang++;
            hang += v.empty() || t.rfind("•", 0) == 0 || hang || t.rfind("\x02/", 0) == 0 ? 2 : 0;
        } else add(lead, t.substr(0, k)), clip(lead, (size_t)std::max(1, col - 1));
        for (size_t i = 0; !i || i < v.size();) {
            while ((i || k != std::string::npos) && (int)lead.size() < hang) lead.push_back({' ', body});
            size_t j = v.empty() ? 0 : fit(v, i, std::max(8, avail - (int)lead.size()), i || k != std::string::npos ? 0 : (size_t)hang);  // a bullet or an indent doesn't stay alone
            lead.insert(lead.end(), v.begin() + (long)i, v.begin() + (long)j);
            out.push_back(lead), lead.clear();
            for (i = std::max<size_t>(j, 1); i < v.size() && v[i].ch == ' ';) i++;
        }
    }
    return out;
}

void Tui::chat(int x, int y0, int x1, int y1, Buffer* b, bool focus) {  // focus: the pane typed in, the one that scrolls back
    long long keep = -1, &bottom = focus ? this->bottom : keep;
    int whole = 0, &skip = focus ? this->skip : whole;
    const Theme& T = c.theme;
    Style def = T.get("default");
    if (focus && scr_buf != b->id) scr_buf = b->id, bottom = -1, skip = move = 0;
    long long first = b->added - (long long)b->lines.size();
    if (bottom >= 0 && bottom < first) bottom = first, skip = 0;  // what it showed is gone (scrollback, /clear)
    if (bottom >= b->added - 1 && !skip) bottom = -1;  // at the end: a tab with one line too
    std::string tf = c.opt("general", "timestamp");
    if (tf.empty()) tf = T.lay("timestamp", "%H:%M");
    bool bare = !b->srv && b->name == "*guide";  // a page: no time, no nick column
    bool gutter = !bare && T.el.count("hilight_bar");  // [colors] hilight_bar: a column at the left edge, a bar in it on every row of a highlighted line
    if (gutter) x++;
    int nw = bare || x1 - x < 60 ? 0 : std::clamp(atoi(lay("nick_width", "12").c_str()), 0, 20);
    bool ts_right = c.opt("general", "timestamp_align") == "right";  // the time at the right edge of the first row, the text wraps short of it
    RGB self_fg = c.on("general", "own_nick_color") ? T.self_nick : -1;  // own_nick_color: a color none of the others has
    long long now = c.now_ms ? c.now_ms() : 0;
    int y = y1, drawn = 0;  // drawn: rows of lines
    int ef = unfold ? 0 : c.fold_flags();
    auto folds = [&](long long n) { int k = fold_kind(b->lines[n - first]); return k >= 0 && (ef & (16 << k)) ? k : -1; };
    static const char* WORD[][2] = {{"joined", "joined"}, {"left", "left"}, {"renamed", "renamed"}, {"", ""}, {"mode set", "modes set"}, {"kicked", "kicked"}, {"topic changed", "topics changed"}};
    // at each midnight "end of Thu 10 Dec" under the day's last line and "start of Fri 11 Dec" over what comes next, as soon
    // as a later line or the clock is past it. Days only go forward: a line stamped before the ones above it is of their day
    const bool days = !bare && b->name.rfind("*", 0) != 0 && time(nullptr) > 1700000000;
    Day last{0, ""};
    auto day_at = [&](time_t t) -> const Day& { if (t >= last.end || t < last.end - 82800) last = day_of(t); return last; };  // mostly the same one: mktime is slow here (23 h: a day the clock changes)
    // a line's rows, and which of them the time and the marker go on (the first, or each in a theme's own whois)
    struct Laid { std::vector<Row> rows; std::vector<bool> head; std::string ts, nk; int nwid = 0, tx = 0, nx = 0, tsw = 0; Style ns; };
    auto laid = [&](const Line& l) {
        Laid o;
        std::string ts = o.ts = bare ? "" : fmt_time(l.ts, tf), nick = bare ? "" : l.nick, text = l.text;
        Style ns = def, st = def;
        static const char* EL[] = {"default", "action", "notice", "join", "part", "quit", "event", "event", "event", "info", "error", "event"};
        static const char* MARK[] = {"", "*", "", "-->", "<--", "<--", "--", "--", "--", "--", "!!", "--"};
        if (l.kind == LK::MSG) {
            ns = over(l.self ? T.get("msg_self") : l.hilight ? T.get("hilight") : Style{nick_rgb(T, l.nick), -1, 0}, def);
            if (l.self && self_fg >= 0) ns.fg = self_fg;
            if (l.self) st = over(T.get("self_text"), def);
            if (l.hilight) st = over(T.get("hilight_text"), def);
            if (auto it = b->nicks.find(irc_lower(l.nick)); it != b->nicks.end()) nick = it->second.prefix.substr(0, 1) + nick;
        } else {
            st = ns = over(T.get(EL[(int)l.kind], l.kind == LK::NICK || l.kind == LK::MODE || l.kind == LK::TOPIC ? "info" : "default"), def);
            if (l.kind == LK::JOIN) st = over(T.get("join_text", "join"), def);  // the text apart from its arrow
            if ((l.kind == LK::PART || l.kind == LK::QUIT) && T.el.count("part_text")) st = over(T.get("part_text"), def);
            if (l.kind == LK::NOTICE) nick = "-" + nick + "-", st = def;
            else nick = MARK[(int)l.kind];
            if (l.kind == LK::ACTION) text = l.nick + " " + text;
        }
        Snote sn;
        const bool snote = l.badge_kind == 's', sn_fmt = snote && c.on("general", "snotice_format");  // *snotices: in colors, or all in the text's
        if (snote) {  // its kind in the nick column
            sn = snote_parse(l), nick = sn.label, st = ns = def;
            if (sn_fmt) ns = over(snote_style(T, sn), def), ns.attr |= A_BOLD;
        }
        size_t fx0 = 0;  // e2e_effect: where the text starts (after the lock)
        if (l.e2e) text = "\xf0\x9f\x94\x92 " + text, fx0 = 3;  // the lock is 2 columns, then a space
        bool typing = l.typed_at && now - l.typed_at < 2100;  // typing_effect: the part typed so far, and the cursor
        auto wf = T.formats.find(whois_key(l.text));
        const bool own = l.badge_kind == 'w' && wf != T.formats.end(), block = l.badge_kind == 'w' || l.badge_kind == 'h', table = l.badge_kind == 't' || l.badge_kind == 'l';
        if (block) text.clear();
        // the text as cells, then cut into rows at spaces
        std::vector<Cell> cells;
        cells.reserve(text.size() + 8);
        if (snote)
            for (auto& [role, s] : sn.parts) {
                Style ps = st, dim = over(T.get("timestamp"), def);
                if (sn_fmt && role == 'n') ps.fg = self_fg >= 0 && irc_lower(s) == irc_lower(b->srv->nick) ? self_fg : nick_rgb(T, s), ps.attr |= A_BOLD;
                if (sn_fmt && role == 'd') ps.fg = dim.fg, ps.attr |= dim.attr & A_DIM;
                if (sn_fmt && role == 'r') ps.attr |= A_ITALIC;
                ::cells(cells, s, ps);
            }
        else if (size_t n = topic_label(l)) {  // "Topic:" bold, the topic in the chat's color
            Style lab = st;
            lab.attr |= A_BOLD;
            ::cells(cells, text.substr(0, n), lab), ::cells(cells, text.substr(n), def);
        } else {
            if (l.kind == LK::INFO && text.rfind("Topic set by ", 0) == 0) st.fg = over(T.get("timestamp"), def).fg, st.attr |= T.get("timestamp").attr & A_DIM;  // under the topic, dimmer than it
            ::cells(cells, text, st);
        }
        if (l.badge_kind == 'n') {  // /names: no marker; dim brackets, the rank mark and the nick as the nick list colors them
            nick.clear();
            for (size_t k = 0, at = 0; k < cells.size(); k++) {
                Cell& ce = cells[k];
                if (ce.ch == ' ') { at = 0; continue; }
                bool edge = at++ == 0 || k + 1 == cells.size() || cells[k + 1].ch == ' ';
                Style s = over(edge ? T.get("timestamp") : at != 2 ? T.get("nicklist") : T.get(ce.ch == '+' ? "nicklist_voice" : "nicklist_op", "nicklist"), def);
                ce.st.fg = s.fg, ce.st.attr = s.attr;
            }
        }
        if (l.badge_kind == 'i') {  // iSekur's notices: INFO in its own colors, then the text
            std::vector<Cell> bd;
            Style bs = note_style(T);
            for (char ch : std::string(" INFO ")) bd.push_back({(uint32_t)ch, bs});
            bd.push_back({' ', st});
            cells.insert(cells.begin(), bd.begin(), bd.end());
            fx0 += bd.size();
        }
        if (l.fx_at && now - l.fx_at < E2E_FX_MS) {  // noise over the text's one-column glyphs; spaces and widths stay, so the wrap holds still
            Style es = over(T.get("e2e", "timestamp"), def);
            size_t n = cells.size() > fx0 ? cells.size() - fx0 : 0;
            for (size_t k = 0; k < n; k++) {
                Cell& ce = cells[fx0 + k];
                bool one = ce.ch && ce.ch != ' ' && cp_width(ce.ch) == 1;
                if (one) if (uint32_t gl = e2e_glyph(l, k, n, now)) ce.ch = gl, ce.st = es;
            }
        }
        if (typing) {
            size_t len = 0;
            for (auto& ce : cells) len += ce.ch != 0;
            long long per = std::min<long long>(33, 2000 / (long long)std::max<size_t>(len, 1));
            size_t n = (size_t)((now - l.typed_at) / per), k = 0, i = 0;
            for (; i < cells.size() && k < n; i++) k += cells[i].ch != 0;
            while (i < cells.size() && !cells[i].ch) i++;  // a wide character's other half
            if (k < len) cells.resize(i), cells.push_back({0x258C, st});
        }
        int tsw = (int)ts.size();
        int tx = ts_right || !tsw ? x : x + tsw + 1;  // no time: timestamp = off
        int nx = tx;
        if (nw) tx += nw + 3;
        o.tx = tx, o.nx = nx, o.tsw = tsw;
        size_t room = std::max(8, x1 - tx - (ts_right && tsw ? tsw + 1 : 0));
        std::string nk;  // cut to its column
        int nwid = 0;
        for (size_t i = 0; i < nick.size();) { uint32_t cp = utf8_next(nick, i); int cw = cp_width(cp); if (nw && nwid + cw > nw) break; utf8_put(nk, cp), nwid += cw; }
        if (l.badge_kind == 'h') nk.clear(), nwid = 0;  // goes under what was typed
        if (!nw && !bare && !block && !table) {  // narrow: the nick goes in front of the text
            std::vector<Cell> pre;
            for (size_t i = 0; i < nk.size();) if (uint32_t cp = utf8_next(nk, i); cp >= 0x20 && (cp < 0x7f || cp > 0x9f)) pre.push_back({cp, ns});
            pre.push_back({' ', def});
            cells.insert(cells.begin(), pre.begin(), pre.end());
        }
        o.ns = ns, o.nk = nk, o.nwid = nwid;
        if (block) {
            if (own) o.rows = whois_own_rows(wf->second, l.text, (int)room, over(T.get("info"), def), def, o.head);
            else if (l.badge_kind == 'h') o.rows = help_rows(T, l.text, (int)room, def);
            else o.rows = whois_rows(T, l.text, (int)room, def, [&](const std::string& n) { return self_fg >= 0 && b->srv && irc_lower(n) == irc_lower(b->srv->nick) ? self_fg : nick_rgb(T, n); });
            cells.clear();
        }
        size_t hang = 0;  // how far the rows under the first are set in: a /list topic goes on under itself
        if (l.badge_kind == 't') {  // the /list table's header: a line under it, the column it is sorted by in the text's color
            Style hs = over(T.get("timestamp"), def), hot = def;
            hs.attr |= A_BOLD | A_UNDER, hot.attr |= A_BOLD | A_UNDER;
            while (cells.size() < room) cells.push_back({' ', hs});
            for (size_t k = 0; k < cells.size(); k++) {
                cells[k].st = hs;
                if (cells[k].ch == 0x25BC || cells[k].ch == 0x25B2)
                    for (size_t j = k + 1, sp = 0; j-- > 0 && (sp += cells[j].ch == ' ') < 2;) cells[j].st = hot;  // "Users ▼"
            }
        } else if (l.badge_kind == 'l') {  // its rows: number, name, users, topic
            size_t k = 0;
            for (int f = 0; f < 3; f++) {
                while (k < cells.size() && cells[k].ch == ' ') k++;
                size_t z = k;
                long users = 0;
                for (; z < cells.size() && cells[z].ch != ' '; z++) if (f == 2) users = users * 10 + (long)cells[z].ch - '0';
                // busy channels stand out: 1000+, 100+, 10+, the rest dim
                Style s2 = f == 1 ? def : over(f == 0 || users < 10 ? T.get("timestamp") : users < 100 ? T.get("join") : users < 1000 ? T.get("status_warn", "action") : T.get("tab_hilight", "action"), def);
                s2.bg = def.bg, s2.fg = readable(s2.fg, s2.bg);
                if (f) s2.attr |= A_BOLD;
                for (; k < z; k++) cells[k].st = s2;
            }
            for (size_t n = 0; n < 2 && k < cells.size() && cells[k].ch == ' '; n++) k++;  // no topic: just the two spaces
            hang = k;
            if (room - std::min(room, hang) < 20) hang = std::min<size_t>(4, room / 4);  // a narrow screen: the topic takes its width under the name
            if (k + 1 < cells.size() && cells[k].ch == '[' && cells[k + 1].ch == '+')  // the server's "[+nt] " modes
                for (; k < cells.size() && cells[k].ch != ' '; k++) cells[k].st = over(T.get("timestamp"), def);
        }
        for (size_t at = 0; at < cells.size() || o.rows.empty();) {
            size_t in = o.rows.empty() ? 0 : hang, fits = room - in, e = std::min(cells.size(), at + fits);
            bool edge = l.badge_kind == 'n' && e < cells.size() && cells[e].ch == ' ';  // /names: a cell ending at the edge stays, or the columns break
            if (e < cells.size() && !edge) {
                size_t sp = e;
                while (sp > at + fits / 2 && cells[sp].ch != ' ') sp--;
                if (cells[sp].ch == ' ' && sp > at) e = sp + 1;
                else if (cells[e].ch == 0) e--;
            }
            Row r;
            r.reserve(in + e - at), r.assign(in, Cell{' ', def});
            r.insert(r.end(), cells.begin() + (long)at, cells.begin() + (long)e);
            o.rows.push_back(std::move(r));
            at = e + edge;
            if (cells.empty()) break;
        }
        o.head.resize(o.rows.size()), o.head[0] = true;
        for (auto& card : l.more().cards) {  // a row for each preview
            Row r;
            ::cells(r, "└ " + card, over(T.get("info"), def)), clip(r, (size_t)std::max(1, x1 - tx));
            o.rows.push_back(r), o.head.push_back(false);
        }
        return o;
    };
    if (focus && move && !b->lines.empty()) {  // scroll(): so many rows up, or down if below 0; a line can be taller than the screen (/help)
        long long at = bottom < 0 ? b->added - 1 : bottom;
        auto height = [&](long long n) { return (int)laid(b->lines[n - first]).rows.size(); };
        int up = skip + move;
        for (int k; up > 0 && at > first && up >= (k = height(at)); at--) up -= k;
        while (up < 0 && at < b->added - 1) up += height(++at);
        if (at == first) up = std::min(up, height(first) - (y1 - y0));  // the top
        bottom = at, skip = std::max(0, up);
        if (at == b->added - 1 && !skip) bottom = -1;
    }
    if (focus) move = 0;
    std::vector<time_t> upto;
    if (days) upto.reserve(b->lines.size());
    if (days) for (auto& l : b->lines) upto.push_back(std::max(l.ts, upto.empty() ? 0 : upto.back()));
    time_t below = bottom < 0 || bottom + 1 >= b->added || !days ? time(nullptr) : upto[bottom + 1 - first];  // the last line, partly below the edge: nothing after it
    auto rule = [&](bool start, const std::string& day) {  // the end on the left in the times' quiet color, the start on the right in one that stands out
        if (y <= y0) return;
        std::string label = (start ? "start of " : "end of ") + day;
        int cols = (int)label.size() + 2, lead = std::max(0, start ? x1 - x - cols - 2 : 2);
        std::string bar;
        for (int k = 0; k < lead; k++) bar += "─";
        bar += " " + label + " ";
        for (int k = lead + cols; k < x1 - x; k++) bar += "─";
        put(x, --y, x1, bar, over(start ? T.get("day", "join") : T.get("timestamp"), def));
    };
    bool rows_gone = false;  // the bottom line is drawn
    for (long long n = bottom < 0 ? b->added - 1 : bottom; n >= first && y > y0; n--) {
        time_t day = 0;  // the midnight this line's day ends at
        if (days) {
            Day d = day_at(upto[n - first]);
            if (below >= d.end) rule(true, day_of(below).name), rule(false, d.name);
            if (y <= y0) break;
            below = upto[n - first], day = d.end;
        }
        auto same = [&](long long m) { return !days || day_at(upto[m - first]).end == day; };  // a fold doesn't cross midnight
        const Line* lp = &b->lines[n - first];
        Line run;  // eventshidemgr: two or more events in a row are one line
        if (ef && folds(n) >= 0 && n > first && folds(n - 1) >= 0 && same(n - 1)) {
            int cnt[7] = {};
            std::vector<std::string> who[7];
            long long m = n;
            for (; m >= first && folds(m) >= 0 && same(m); m--) {
                int k = folds(m);
                const Line& e = b->lines[m - first];
                cnt[k]++;
                if (std::find(who[k].begin(), who[k].end(), e.nick) == who[k].end()) who[k].insert(who[k].begin(), e.nick);
            }
            std::string t;
            for (int k : {1, 0, 2, 3, 4, 5, 6}) {  // who left before who joined: someone in both most likely came back
                if (!cnt[k]) continue;
                t += (t.empty() ? "⇄ " : ", ") + std::to_string(cnt[k]) + " " + WORD[k][cnt[k] > 1];
                if (ef & 2) {
                    std::string w;
                    for (size_t i = 0; i < who[k].size() && i < 3; i++) w += (i ? ", " : "") + who[k][i];
                    t += " (" + w + (who[k].size() > 3 ? ", +" + std::to_string(who[k].size() - 3) : "") + ")";
                }
            }
            run = Line{lp->ts, LK::NICK, "", t + " ›"};
            lp = &run, n = m + 1;
            if (days) below = upto[n - first];
        }
        const Line& l = *lp;
        Laid o = laid(l);
        size_t under = drawn || rows_gone ? 0 : std::min<size_t>((size_t)skip, o.rows.size() - 1);  // rows of the bottom line that are below the edge
        rows_gone = true;
        for (size_t r = o.rows.size() - under; r-- > 0 && y > y0; drawn++) {
            y--;
            if (gutter && l.hilight) put(x - 1, y, x, "\u258e", {T.get("hilight_bar").fg, def.bg, 0});
            for (size_t i = 0; i < o.rows[r].size() && o.tx + (int)i < x1; i++) g[y * w + o.tx + i] = o.rows[r][i];
            if (nw) put(o.tx - 2, y, x1, T.lay("separator", "│"), over(T.get("separator"), def));
            if (!o.head[r]) continue;
            put(ts_right ? x1 - o.tsw : x, y, x1, o.ts, over(T.get("timestamp"), def));
            if (nw) put(o.nx + nw - o.nwid, y, o.tx - 2, o.nk, o.ns);
        }
    }
    if (focus) page = std::max(1, drawn - 1);
}

int x256(RGB v) {  // the nearest of xterm's 256: the 6x6x6 cube or the gray ramp
    int r = v >> 16 & 255, g = v >> 8 & 255, b = v & 255;
    auto q = [](int x) { return x < 48 ? 0 : x < 115 ? 1 : (x - 35) / 40; };
    auto lv = [](int i) { return i ? 55 + 40 * i : 0; };
    int qr = q(r), qg = q(g), qb = q(b), avg = (r + g + b) / 3, gi = std::clamp((avg - 3) / 10, 0, 23), gv = 8 + 10 * gi;
    auto d = [&](int x, int y, int z) { return (r - x) * (r - x) + (g - y) * (g - y) + (b - z) * (b - z); };
    return d(gv, gv, gv) < d(lv(qr), lv(qg), lv(qb)) ? 232 + gi : 16 + 36 * qr + 6 * qg + qb;
}
static std::string sgr(const Style& s, bool c256) {
    std::string o = "\x1b[0";
    const char* A[] = {";1", ";3", ";4", ";7", ";2"};
    for (int i = 0; i < 5; i++) if (s.attr >> i & 1) o += A[i];
    auto col = [&](const char* k, RGB v) {
        if (v < 0) return;
        if (c256) o += std::string(k) + "5;" + std::to_string(x256(v));
        else o += std::string(k) + "2;" + std::to_string(v >> 16 & 255) + ";" + std::to_string(v >> 8 & 255) + ";" + std::to_string(v & 255);
    };
    col(";38;", s.fg), col(";48;", s.bg);
    return o + "m";
}

std::string Tui::flush(bool full) {  // the cells that changed
    std::string o;
    Style at{-2, -2, -1};
    RGB under = c.theme.get("default").bg;
    if (bool m = c.opt("general", "colors") == "256"; m != c256) c256 = m, full = true;
    if (full) o += "\x1b[0m\x1b[2J";
    if (full || tint_seen != c.tint_ver) shown.assign(g.size(), {0xffffffff, {}});
    tint_seen = c.tint_ver;
    static_assert(sizeof(Cell) == 16);  // no gaps: a row can be compared as bytes
    for (int y = 0; y < h; y++) {
        if (!memcmp(&g[(size_t)y * w], &shown[(size_t)y * w], w * sizeof(Cell))) continue;  // most rows, most times
        int pen = -1;
        for (int x = 0; x < w; x++) {
            size_t i = (size_t)y * w + x;
            if (g[i] == shown[i] || !g[i].ch) continue;
            if (pen != x) o += "\x1b[" + std::to_string(y + 1) + ";" + std::to_string(x + 1) + "H";
            if (!(at == g[i].st)) at = g[i].st, o += sgr(c.shade(at, under), c256);
            utf8_put(o, g[i].ch);
            pen = x + (x + 1 < w && !g[i + 1].ch ? 2 : 1);
        }
    }
    shown.swap(g);
    return o;
}

std::string Tui::render() {
    if (c.exits != exits_seen) { quit = true; return ""; }  // /exit
    c.about_anim();
    if (c.locked && c.saver.empty()) {  // /lock: only the box, with a padlock over it, as iSekur's. ponytail: drawn whole each time, flush() sends what changed
        bool full = stale || shown.size() != (size_t)w * h;
        stale = false, clock.clear(), seen = ~0u;
        const Theme& T = c.theme;
        Style def = T.get("default"), bs = over(T.get("menu", "nicklist"), def), ls = over(T.get("menu_border", "separator"), bs), hs = bs, ns = over(T.get("timestamp", "menu"), bs),
              fs = over(T.get("input"), bs), es = over(T.get("error"), bs);
        for (Style* st : {&ls, &ns, &es}) st->bg = bs.bg;
        hs.attr |= A_BOLD;
        g.assign((size_t)w * h, {' ', def});
        long long ms = c.lock_anim && c.now_ms ? c.now_ms() - c.lock_anim_at : 1 << 30;
        std::vector<std::string> info;
        if (!c.lock_msg.empty()) info.push_back(c.lock_msg);
        int bw = std::min(w - 2, 48), inner = bw - 4, bh = 5 + (int)info.size(), by = std::max(0, (h - bh) / 2 - 1);
        int dx = 0, dy = 0, lift = 0;
        bool red = false;
        if (c.lock_anim == 'l' && ms < 650) {  // drops in from the top, a little past its spot, then back; the shackle closes as it lands
            double t = ms / 650.0, u = t - 1, e = 1 + 2.70158 * u * u * u + 1.70158 * u * u;
            dy = (int)std::lround((e - 1) * (by + bh + 6));
            lift = t < 0.75 ? 2 : t < 0.9 ? 1 : 0;
        } else if (c.lock_anim == 'f' && ms < 450) {  // a wrong password: it shakes, red
            double t = ms / 450.0;
            dx = (int)std::lround(3 * std::sin(t * 6 * M_PI) * (1 - t)), red = true;
        }
        auto row = [&](int y) { return y >= 0 && y < h; };
        int x0 = std::clamp((w - bw) / 2 + dx, 0, w - bw), y0 = by + dy, x1 = x0 + bw;
        std::string bar;
        for (int i = 0; i < bw - 2; i++) bar += "\xe2\x94\x80";
        for (int y = y0; y < y0 + bh; y++) {
            if (!row(y)) continue;
            fill(x0, y, x1, bs);
            put(x0, y, x1, "\xe2\x94\x82", ls), put(x1 - 1, y, x1, "\xe2\x94\x82", ls);
        }
        if (row(y0)) put(x0, y0, x1, "\xe2\x94\x8c" + bar + "\xe2\x94\x90", ls), put(x0 + 2, y0, x1 - 1, " iSekur is locked ", hs);
        if (row(y0 + bh - 1)) put(x0, y0 + bh - 1, x1, "\xe2\x94\x94" + bar + "\xe2\x94\x98", ls);
        int yy = y0 + 1;
        for (auto& l : info) { if (row(yy)) put(x0 + 2, yy, x0 + 2 + inner, l, es); yy++; }
        int fx = x0 + 2, cx = fx, cy = yy;
        if (row(yy)) {
            fx = put(x0 + 2, yy, x0 + 2 + inner, "password: ", hs);
            int avail = std::max(1, x0 + 2 + inner - fx);
            fill(fx, yy, fx + avail, fs);
            size_t n = 0;
            for (unsigned char ch : lockp) n += (ch & 0xc0) != 0x80;
            while (pass_dots.size() < n) pass_dots.push_back((uint8_t)(1 + rand() % 3));  // 1-3 dots a key: you see each land, a watcher can't count the length
            pass_dots.resize(n);
            std::string shown;
            for (uint8_t d : pass_dots) shown.append(d, '*');
            int off = std::max(0, (int)shown.size() - avail + 1);
            cx = put(fx, yy, fx + avail, shown.substr(off), fs);
        }
        if (row(yy + 2)) put(x0 + 2, yy + 2, x0 + 2 + inner, "Enter: unlock \xc2\xb7 Esc: saver \xc2\xb7 Alt+D: detach", ns);
        if (by >= 7) {  // the padlock, if there is room
            Style ps = red ? over(T.get("error"), def) : ls;
            ps.bg = def.bg, ps.attr |= A_BOLD;
            int px = std::clamp((w - 9) / 2 + dx, 0, w - 9), py = by + dy - 6;
            auto at = [&](int x, int y, const std::string& t) { if (row(y)) put(x, y, w, t, ps); };
            at(px + 2, py - lift, "\xe2\x95\xad\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2\x95\xae");  // ╭───╮: the shackle, its legs down to the body
            for (int y = py - lift + 1; y <= py + 1; y++) at(px + 2, y, "\xe2\x94\x82   \xe2\x94\x82");
            at(px, py + 2, "\xe2\x95\xad\xe2\x94\x80\xe2\x94\xb4\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2\x94\xb4\xe2\x94\x80\xe2\x95\xae");  // ╭─┴───┴─╮
            at(px, py + 3, red ? "\xe2\x94\x82   \xe2\x9c\x95   \xe2\x94\x82" : "\xe2\x94\x82   \xe2\x97\x8f   \xe2\x94\x82");  // │   ●   │ (✕ when it shakes)
            at(px, py + 4, "\xe2\x95\xb0\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2\x94\x80\xe2\x95\xaf");
        }
        return "\x1b[?25l" + flush(full) + "\x1b[0m\x1b[" + std::to_string(std::min(h, std::max(1, cy + 1))) + ";" + std::to_string(std::min(w, cx + 1)) + "H\x1b[?25h";
    }
    if (!c.saver.empty()) {
        long long ms = c.now_ms();
        if (ms - saver_at < 90) return "";  // ponytail: ~10 frames a second, SSH encrypts each
        bool full = stale || shown.size() != (size_t)w * h;
        saver_at = ms, stale = false, clock.clear();
        saver.frame(c.saver, w, h, ms, g);
        return "\x1b[?25l" + flush(full);
    }
    long long ms = c.now_ms ? c.now_ms() : 0;
    bool anim = c.typing_until > ms && ms - anim_at >= 50;  // typing_effect: a line types itself out, ~20 frames a second
    time_t t0 = time(nullptr);
    if (!stale && seen == c.ver && !clock.empty() && t0 / 60 == clock_min && c.bells == bells_seen && osc.empty() && !anim) return "";  // 20 times a second on an idle console
    clock_min = t0 / 60;
    std::string now = fmt_time(t0, "%H:%M"), pre;
    if (bool m = c.on("general", "mouse") && !mouse_off; m != mouse) mouse = m, pre = m ? "\x1b[?1000h\x1b[?1006h" : "\x1b[?1000l\x1b[?1006l";  // clicks and the wheel, as SGR reports
    if (std::string cs = c.opt("general", "cursor"); cs != cursor_was) cursor_was = cs, pre += cs == "block" ? "\x1b[2 q" : "\x1b[1 q";  // DECSCUSR
    if (!osc.empty()) pre += osc, osc.clear();
    if (c.bells != bells_seen) {  // bell_notifications: most terminals flash, bounce or beep
        bells_seen = c.bells;
        if (c.on("general", "bell_notifications")) pre += "\a";
    }
    if (!stale && seen == c.ver && clock == now && !anim) return pre;
    if (anim) anim_at = ms;
    bool full = stale || shown.size() != (size_t)w * h;
    stale = false, seen = c.ver, clock = now;
    const Theme& T = c.theme;
    Buffer* b = c.active;
    Server* s = b->srv;
    Style def = T.get("default"), tab = T.get("tabbar"), top = T.get("topic"), stat = T.get("status");
    g.assign((size_t)w * h, {' ', def});
    bool page_tab = b->name == "*guide" && !b->srv;
    std::string pos = c.opt("general", "tab_bar_position");
    bool top_bar = pos == "top" && !page_tab && tabbar;
    int side = w >= 60 && !page_tab && !top_bar && tabbar ? std::clamp(atoi(lay("tab_bar_width", "20").c_str()), 10, std::min(60, w / 3)) : 0;
    int yt = top_bar ? 2 : 1;  // the first row under the topic (and the tab rows: set once they are known)
    int tl = pos == "right" ? 0 : side, tr = pos == "right" ? side : 0;  // the tab list's width at the left, at the right
    int lo = tl ? tl + 1 : 0, hi = w - (tr ? tr + 1 : 0);  // what is between them
    Buffer* other = c.split_buf && c.split_buf != b ? c.split_buf : nullptr;  // /split: the second pane's tab
    int right = nicklist && !other && w >= 80 && b->type == BT::CHANNEL && T.lay("nicklist", "on") != "off" ? std::clamp(atoi(lay("nicklist_width", "18").c_str()), 8, std::min(40, (hi - lo) / 3)) : 0;  // ponytail: no nicklist while split
    bool nl_left = c.opt("general", "nicklist_side") == "left";
    int nl0 = nl_left ? lo : hi - right;  // the nick list's first column: its names after the │ (right), before it (left)

    fill(0, 0, w, top);
    {  // the topic bar's text, as iSekur's: the topic; a network's tab says where it is and how it is; the home tab what this is
        std::string topic;
        if (b->type == BT::CHANNEL) topic = b->topic;
        else if (b->name == "*guide" && !b->srv) topic = "First steps guide: \u2190 \u2192 turn the pages \u00b7 /guide N jumps \u00b7 q, Esc or Ctrl+W closes";
        else if (b->type == BT::QUERY && b->name == "*about" && !b->srv) topic = "About iSekur";
        else if (b->type == BT::QUERY) topic = "Query with " + b->name;
        else if (s) {
            static const char* ST[] = {"disconnected", "connecting", "registering", "connected"};
            std::string sec = "server." + s->name;
            topic = c.opt(sec, "host") + ":" + c.opt(sec, "port") + (c.on(sec, "tls") ? " (TLS)" : "") + " - " + ST[(int)s->state];
        } else topic = "iSekur - multi-server IRC with a built-in webchat";
        if (topicbar) put(1, 0, w, topic, top);
    }

    tabs_w = 0, top_tabs.clear();
    tab_rows.clear();  // the tabs shown: a /fold'ed network's channels aren't, nor the console's
    const bool nums = c.on("general", "tab_numbers");
    int at = 0;
    for (size_t i = 0; i < c.bufs.size(); i++) {
        Buffer* t = c.bufs[i].get();
        if (t->type != BT::STATUS && c.head(t) && c.head(t)->collapsed) { if (t == b) at = std::max(0, (int)tab_rows.size() - 1); continue; }
        if (t == b) at = (int)tab_rows.size();
        tab_rows.push_back((int)i);
    }
    static const char* ACT[] = {"tabbar", "tab_data", "tab_msg", "tab_hilight"};
    auto tab_look = [&](Buffer* t, std::string& un) {  // its style; un: the unread count, or +N for a folded network or console
        const bool star = t != b && t->activity < 2 && star_tab(t);  // its own color, bold with something new
        Style st = over(star ? T.star : T.get(t == b ? "tab_active" : t->activity ? ACT[t->activity] : !t->srv ? "tab_home" : t->type == BT::STATUS ? "tab_server" : "tabbar"), tab);
        if (star && t->activity) st.attr |= A_BOLD;
        un = t->unread ? " " + std::to_string(t->unread) : "";
        if (t->collapsed) {  // folded: +N, lit as its busiest hidden tab
            int n = 0, act = 0;
            for (auto& x : c.bufs) if (x->srv == t->srv && x.get() != t) n++, act = std::max(act, x->activity);
            if (n) un = " +" + std::to_string(n) + un;
            if (act > t->activity && t != b) st = over(T.get(ACT[act]), tab);
        }
        return st;
    };
    auto cols = [](const std::string& x) { int n = 0; for (size_t i = 0; i < x.size();) n += cp_width(utf8_next(x, i)); return n; };
    top_rows = 1;
    if (top_bar) {  // the tabs wrap onto more rows (up to 3), whole labels; past that the last row scrolls, ‹N and N› counting the hidden ones, as iSekur's
        std::vector<std::string> lab;
        std::vector<int> wid;
        for (int i : tab_rows) {
            Buffer* t = c.bufs[i].get();
            std::string un;
            tab_look(t, un);
            lab.push_back(" " + (nums ? c.num_tag(t) : "") + buf_label(c, t) + (t->muted ? " \xf0\x9f\x94\x87" : "") + (c.e2e_on(t) ? " \xf0\x9f\x94\x92" : "") + un + " ");
            wid.push_back(cols(lab.back()));
        }
        int nt = (int)lab.size();
        std::vector<int> starts{0};
        for (int i = 0, x = 0; i < nt; i++) {
            if (x && x + wid[i] > w) starts.push_back(i), x = 0;
            x += wid[i];
        }
        if (starts.size() > 3) starts.resize(3);
        top_rows = (int)starts.size();
        for (int r = 0; r < top_rows; r++) {
            int ty = 1 + r, from = starts[r], to = r + 1 < top_rows ? starts[r + 1] : nt;
            fill(0, ty, w, tab);
            if (from >= to) continue;
            int a = std::clamp(at, from, to - 1), total = 0, first = from, lm = 0, rm = 0;
            for (int i = from; i < to; i++) total += wid[i];
            auto pick = [&] {
                int span = 0;
                first = from;
                for (int i = from; i <= a; i++) span += wid[i];
                while (span > w - lm - rm && first < a) span -= wid[first++];
            };
            if (total > w) rm = 4, pick();
            if (first > from) lm = 4, pick();
            int last = first, x = lm;
            for (int i = first; i < to && (i == first || x + wid[i] <= w - rm); i++) {
                std::string un;
                Style st = tab_look(c.bufs[tab_rows[i]].get(), un);
                int e = put(x, ty, w - rm, lab[i], st);
                top_tabs.push_back({x, e, tab_rows[i], r});
                x = e, last = i;
            }
            auto more = [&](int f, int t2, bool left) {  // how many are out of sight, lit as the busiest of them
                int act = 0;
                for (int i = f; i < t2; i++) act = std::max(act, c.bufs[tab_rows[i]]->activity);
                Style ms = act ? over(T.get(ACT[act]), tab) : tab;
                std::string num = std::to_string(t2 - f), m = left ? "\xe2\x80\xb9" + num : num + "\xe2\x80\xba";
                int x0 = left ? 1 : w - (int)num.size() - 2;
                put(x0, ty, w, m, ms);
                top_tabs.push_back({left ? 0 : x0, left ? lm : w, tab_rows[left ? t2 - 1 : f], r});
            };
            if (first > from) more(from, first, true);
            if (last < to - 1) more(last + 1, to, false);
        }
        yt = 1 + top_rows;
    }
    if (side) {
        int tx = tr ? w - side : 0, rows = h - 3;
        for (int y = 1; y < h - 2; y++) fill(tx, y, tx + side, tab);
        int from = std::max(0, std::min(at - rows / 2, (int)tab_rows.size() - rows));
        tabs_w = side, tabs_from = from, tabs_x = tx;  // for a click
        for (int r = from; r < (int)tab_rows.size() && r - from < rows; r++) {
            int i = tab_rows[r];
            Buffer* t = c.bufs[i].get();
            std::string un;
            Style st = tab_look(t, un);
            int y = 1 + r - from;
            fill(tx, y, tx + side, st);
            // as iSekur's tree: the number, then ├ or └ joining a network's channels and queries to it
            bool kid = t->type != BT::STATUS;  // of a network, or of the first tab
            bool last = kid && (r + 1 >= (int)tab_rows.size() || c.bufs[tab_rows[r + 1]]->srv != t->srv);
            int nw = (int)std::to_string(c.bufs.size()).size(), ex = tx + side - (int)un.size();
            int no = c.tab_num(t);
            std::string num = no < 0 ? "" : std::to_string(no);
            int x2 = nums ? put(tx + nw - (int)num.size(), y, ex, num + " ", st) : put(tx, y, ex, " ", st);
            if (kid) {
                Style ln = over(T.get("tree_lines", "separator"), st);
                ln.bg = st.bg;
                x2 = put(x2, y, ex, last ? "\u2514 " : "\u251c ", ln);
            }
            Style ns = st;
            if (t->type == BT::STATUS && t->srv) ns.attr |= A_BOLD;
            put(x2, y, ex, buf_label(c, t) + (t->muted ? " \xf0\x9f\x94\x87" : "") + (c.e2e_on(t) ? " \xf0\x9f\x94\x92" : ""), ns);
            put(ex, y, tx + side, un, st);
        }
    }
    nl_names.clear(), nl_x0 = nl_x1 = 0;
    if (right) {
        Style nl = T.get("nicklist"), bd = over(T.get("nicklist_border"), def);
        std::vector<const Nick*> v;
        std::vector<std::vector<const Nick*>> ranks(s->prefix_chars.size() + 1);  // the map is in order: each rank's nicks as they come, no sort
        for (auto& [k, e] : b->nicks) ranks[e.prefix.empty() ? s->prefix_chars.size() : std::min(s->prefix_chars.find(e.prefix[0]), s->prefix_chars.size())].push_back(&e);
        v.reserve(b->nicks.size());
        for (auto& r : ranks) v.insert(v.end(), r.begin(), r.end());
        int users = (int)v.size();
        if (T.lay("nicklist_groups", "off") == "on")  // a heading over each rank: a null, its name taken from the nick under it
            for (size_t i = 0; i < v.size(); i++)
                if (!i || v[i]->prefix.substr(0, 1) != v[i - 1]->prefix.substr(0, 1)) v.insert(v.begin() + (long)i++, nullptr);
        for (size_t i = 0; i < v.size() && i < (size_t)h; i++) nl_names.push_back(v[i] ? v[i]->nick : "");  // what fits
        nl_x0 = nl0, nl_x1 = nl0 + right, nl_y0 = yt;
        for (int y = yt; y < h - 2; y++) {
            fill(nl0, y, nl0 + right, nl);
            put(nl_left ? nl0 + right - 1 : nl0, y, nl0 + right, "│", bd);
            int nx = nl_left ? nl0 : nl0 + 1, ne = nl_left ? nl0 + right - 1 : nl0 + right;
            size_t i = y - yt - 1;
            bool more = y == h - 3 && v.size() > i + 1;
            if (y == yt) put(nx + 1, y, ne, std::to_string(users) + (users == 1 ? " user" : " users"), over(T.get("nicklist_title"), nl));
            else if (more) put(nx + 1, y, ne, "+" + std::to_string(std::count_if(v.begin() + (long)i, v.end(), [](auto n) { return n; })) + " more", over(T.get("nicklist_title"), nl));
            else if (i < v.size() && !v[i]) put(nx + 1, y, ne, rank_name(v[i + 1]->prefix), over(T.get("nicklist_title"), nl));
            else if (i < v.size()) {
                Style st = over(!v[i]->prefix.empty() && v[i]->prefix[0] != '+' ? T.get("nicklist_op") : !v[i]->prefix.empty() ? T.get("nicklist_voice") : nl, nl);
                if (v[i]->away) st.attr |= A_DIM;
                put(nx + 1, y, ne, (v[i]->prefix.empty() ? std::string(" ") : v[i]->prefix.substr(0, 1)) + v[i]->nick, st);
            }
        }
    }
    int x0 = lo, x1 = hi - (right ? right + 1 : 0);
    if (right && nl_left) x0 = lo + right + 1, x1 = hi;
    pane = {};
    if (other) {  // the focused tab gets the first pane; the other its own title row
        bool side_by = c.split_mode == 1 || (c.split_mode == 0 && x1 - x0 >= 100);
        Style bd = over(T.get("nicklist_border"), def), tt = over(T.get("topic"), def);
        if (side_by) {
            int mid = x0 + (x1 - x0) / 2;
            chat(x0, yt, mid, h - 2, b, true);
            for (int y = yt; y < h - 2; y++) put(mid, y, mid + 1, "│", bd);
            fill(mid + 1, yt, x1, tt), put(mid + 2, yt, x1, other->name, tt);
            chat(mid + 1, yt + 1, x1, h - 2, other, false);
            pane = {mid + 1, yt, x1, h - 2};
        } else {
            int mid = yt + (h - 2 - yt) / 2;
            chat(x0, yt, x1, mid, b, true);
            fill(x0, mid, x1, tt), put(x0 + 1, mid, x1, other->name, tt);
            chat(x0, mid + 1, x1, h - 2, other, false);
            pane = {x0, mid, x1, h - 2};
        }
    } else chat(x0, yt, x1, h - 2, b, true);

    fill(0, h - 2, w, stat);
    // as iSekur's: [10:32] [nick(+modes)] [3:net/#chan(+modes)] [Lag 1.2s] [away: net] [Act: 2,4], the items at the right
    Style sh = over(T.get("status_hi", "status"), stat);
    int sx = 1;
    auto seg = [&](const std::string& in_, Style is) {
        sx = put(sx, h - 2, w, "[", stat), sx = put(sx, h - 2, w, in_, is), sx = put(sx, h - 2, w, "] ", stat);
    };
    auto act_name = [&](const Buffer* t) { int n = c.tab_num(t); return n < 0 ? t->name : std::to_string(n); };  // in [Act: ...]
    // the $words of a theme's [formats] status and prompt (the webchat's barVars in web/index.html)
    auto bar_vars = [&]() {
        std::string tab = buf_label(c, b);
        return std::map<std::string, std::string>{{"time", now}, {"win", c.tab_num(b) < 0 ? "-" : std::to_string(c.tab_num(b))}, {"tab", tab},
            {"chan", b->type == BT::CHANNEL ? tab : ""}, {"query", b->type == BT::QUERY ? tab : ""},
            {"modes", b->modes.empty() ? "" : "+" + b->modes}, {"nick", s ? s->nick : ""},
            {"users", b->type == BT::CHANNEL && !b->nicks.empty() ? std::to_string(b->nicks.size()) : ""},
            {"umodes", s && !s->umodes.empty() ? "+" + s->umodes : ""}, {"net", s ? c.net_label(s) : ""}};
    };
    if (auto f = T.formats.find("status"); f != T.formats.end()) {  // the theme's own start of the bar
        Style val = sh;
        val.attr |= stat.attr & A_REV;
        int keep = 0;  // [Act: ...] stays on a narrow screen: the theme's line is cut first
        for (auto& t : c.bufs) if (t->activity) keep += (int)act_name(t.get()).size() + 1;
        int end = w - (keep ? keep + 8 : 0);  // "[Act: " "] " and the space after the line
        for (auto& [t, is_val] : bar_format(f->second, bar_vars())) sx = put(sx, h - 2, end, t, is_val ? val : stat);
        sx = put(sx, h - 2, w, " ", stat);
    } else {
        seg(now, sh);
        if (s) seg(s->nick + (s->umodes.empty() ? "" : "(+" + s->umodes + ")"), sh);
        seg(c.num_tag(b) + (s && b->type != BT::STATUS ? c.net_label(s) + "/" : "") + buf_label(c, b) + (b->modes.empty() ? "" : "(+" + b->modes + ")"), sh);
    }
    bool lag_item = false;
    for (auto& it : split(c.opt("general", "statusbar"), ' ')) lag_item |= it == "lag";
    if (s && s->state == SS::CONNECTED && (s->lag_ms >= 1000 || lag_item)) { char lg[32]; snprintf(lg, sizeof lg, "Lag %.1fs", s->lag_ms / 1000.0); seg(lg, sh); }
    else if (s && s->state != SS::CONNECTED) seg(s->state == SS::DISCONNECTED ? "disconnected" : "connecting", T.get("error"));
    if (!b->typing.empty()) {  // +typing
        std::string who;
        for (auto& [k, until] : b->typing) { auto it = b->nicks.find(k); who += (who.empty() ? "" : ", ") + (it != b->nicks.end() ? it->second.nick : b->type == BT::QUERY ? b->name : k); }
        seg(who + (b->typing.size() > 1 ? " are typing\u2026" : " is typing\u2026"), stat);
    }
    {
        std::string away;  // [away: net, net]: every network you're away on
        for (auto& x : c.servers) if (x->away && x->state == SS::CONNECTED) away += (away.empty() ? "" : ", ") + c.net_label(x.get());
        if (!away.empty()) sx = put(sx, h - 2, w, "[away: ", stat), sx = put(sx, h - 2, w, away, sh), sx = put(sx, h - 2, w, "] ", stat);
    }
    if (!c.update_ver.empty()) { Style us = sh; us.attr |= A_BOLD; seg("\u2191v" + c.update_ver, us); }
    {
        bool any = false;
        for (size_t i = 0; i < c.bufs.size(); i++) {
            int a = c.bufs[i]->activity;
            if (!a) continue;
            if (!any) sx = put(sx, h - 2, w, "[Act: ", stat), any = true; else sx = put(sx, h - 2, w, ",", over(T.get("tab_data"), stat));
            sx = put(sx, h - 2, w, act_name(c.bufs[i].get()), over(T.get(a == 3 ? "tab_hilight" : a == 2 ? "tab_msg" : "tab_data"), stat));
        }
        if (any) sx = put(sx, h - 2, w, "] ", stat);
    }
    if (bottom >= 0) { Style ms = sh; ms.attr |= A_BOLD; seg("-- MORE --", ms); }
    if (!flash.empty() || !c.flash.empty()) seg(flash.empty() ? c.flash : flash, sh);  // a key's, or a command's "it's done"
    sx -= 1;
    {  // /statusbar's items at the right edge, each in its level's color; the last ones drop when it won't fit
        auto bar = c.bar_items(s);
        std::vector<std::pair<std::string, Style>> items;
        for (auto& it : bar) if (it.first.rfind("lag:", 0) != 0) items.push_back(it);  // the lag item is the [Lag] above
        Style is = over(T.get("status_info", "status_hi"), stat);
        for (; !items.empty(); items.pop_back()) {
            int bw = -1;
            for (auto& it : items) { bw++; for (size_t i = 0; i < it.first.size();) bw += cp_width(utf8_next(it.first, i)); }
            if (w - bw - 1 > sx) {
                int bx = w - bw - 1;
                for (size_t k = 0; k < items.size(); k++) {
                    Style st = is;
                    if (items[k].second.fg >= 0) st.fg = items[k].second.fg, st.attr |= items[k].second.attr;
                    bx = put(put(bx, h - 2, w, k ? " " : "", stat), h - 2, w, items[k].first, st);
                }
                break;
            }
        }
    }

    // the input line, scrolled sideways so the cursor shows
    Style in = T.get("input");
    fill(0, h - 1, w, in);
    bool asked = c.ask_buf == b && !c.ask_web;  // a password asked for: dots, the prompt says what for
    if (!pasted.empty()) {  // paste_confirm
        put(0, h - 1, w, "Send " + std::to_string(pasted.size()) + " lines to " + (b->srv ? b->name : "the console") + "? y sends them, any other key goes back to edit", over(T.get("input_prompt"), in));
        return pre + "\x1b[?25l" + flush(full);
    }
    std::string prompt = "[" + buf_label(c, b) + "] ";
    if (auto f = T.formats.find("prompt"); f != T.formats.end()) {  // the theme's own, with a space after it; empty: none
        prompt.clear();
        for (auto& run : bar_format(f->second, bar_vars())) prompt += run.first;
        if (!prompt.empty()) prompt += ' ';
    }
    if (!c.on("general", "input_prompt")) prompt.clear();
    int px = put(0, h - 1, w, asked ? "[" + c.ask_label + "] " : prompt, over(T.get("input_prompt"), in));
    auto width = [&](size_t a, size_t z) { int n = 0; while (a < z) n += cp_width(utf8_next(line, a)); return n; };
    size_t from = 0;
    while (!asked && from < cur && width(from, cur) >= w - px - 1) utf8_next(line, from);
    int dots = 0;
    for (size_t i = 0; asked && i < line.size(); i++) dots += ((unsigned char)line[i] & 0xc0) != 0x80;
    std::string vis;  // Ctrl+B and the other format codes: as ␂, one column each, like width() counts them
    for (size_t i = from; !asked && i < line.size(); i++) if ((unsigned char)line[i] < 0x20) utf8_put(vis, 0x2400 + (unsigned char)line[i]); else vis += line[i];
    put(px, h - 1, w, asked ? std::string(std::min(dots, std::max(0, w - px - 1)), '*') : vis, in);
    int cx = std::min(w - 1, px + (asked ? dots : width(from, cur))), cy = h - 1;
    sugg_box = {};
    std::vector<Sugg> sg;
    if (int from = dlg || asked || browsing() ? -1 : suggest(sg); from < 0 || sugg_sel >= (int)sg.size()) {  // live suggestions: Up/Down pick, Enter, Tab or a click take
        sugg_sel = -1;
        if (from != -2) sg.clear();  // -2: a usage or a value to read, nothing to pick
    }
    if (!sg.empty()) {
        int sz = (int)sg.size(), n = std::min(sz, std::max(1, (h - 4) / 2));
        int off = std::max(0, std::min(sugg_sel >= n - 1 ? sugg_sel - n + 2 : 0, sz - n));  // the highlight stays above "... more"
        sugg_box = {x0, h - 2 - n, x1, off + n < sz ? n - 1 : n, off};
        // as in iSekur: a setting is key = value, a command its name, its usage in the input's own color, its summary in info's
        Style ks = over(T.get("input"), def), kk = over(T.get("set_key", "info"), ks), kv = over(T.get("set_value", "input"), ks), ke = over(T.get("separator"), ks),
              ku = over(T.get("sugg_usage", "input"), ks), kd = over(T.get("sugg_desc", "info"), ks), er = over(T.get("error"), ks);
        ku.attr &= ~A_BOLD, kd.attr &= ~A_BOLD;
        for (Style* st : {&kk, &kv, &ku, &kd, &er}) st->fg = readable(st->fg, st->bg);  // light themes: their key and info colors are for the chat's background
        for (int row = 0; row < n; row++) {
            int i = off + row, y = h - 2 - n + row;
            fill(x0, y, x1, ks);
            if (row == n - 1 && i < sz - 1) { put(x0 + 1, y, x1, "... " + std::to_string(sz - i) + " more", ks); break; }
            const Sugg& g = sg[i];
            Style rk = kk, re = g.sep != " = " ? ku : ke, rv = g.sep != " = " ? kd : kv, rs = ks;
            if (i == sugg_sel) { for (Style* st : {&rk, &re, &rv, &rs}) st->attr |= A_REV; fill(x0, y, x1, rs); }
            int x = put(x0 + 1, y, x1, g.word, rk);
            if (g.at.empty()) x = put(x, y, x1, g.sep, re);
            else {  // a usage: the field being typed stands out; a long one (/server's) starts later, so that it is in sight
                Style rm = g.bad ? er : kk;
                rm.attr |= A_BOLD | A_UNDER;
                auto at = g.at;
                std::sort(at.begin(), at.end());
                size_t p = 0;
                if (int room = x1 - x - 1; (int)at[0].second > room) {
                    p = std::min(at[0].first, g.sep.size() - std::min(g.sep.size(), (size_t)std::max(room - 3, 1)));
                    while (p < at[0].first && g.sep[p - 1] != ' ') p++;  // from a word's start
                    x = put(x, y, x1, " \u2026 ", re);
                }
                for (auto& [a, z] : at) {
                    if (a > p) x = put(x, y, x1, g.sep.substr(p, a - p), re);
                    x = put(x, y, x1, g.sep.substr(a, z - a), rm), p = z;
                }
                x = put(x, y, x1, g.sep.substr(p), re);
            }
            put(x, y, x1, g.val, rv);
        }
    }
    if (!dlg && !asked && pal_on()) draw_pal(h - 1);  // Ctrl+C's palette
    if (dlg == 3) draw_settings(cx, cy);
    else if (dlg == 4) draw_keys(cx, cy);
    else if (dlg == 5) draw_logs(cx, cy);
    else if (dlg == 6) draw_ctx();
    else if (dlg == 7) draw_themes(cx, cy);
    else if (dlg) draw_dialog(cx, cy);
    if (dlg && !(editing || (dlg == 3 && ssearch) || (dlg == 5 && lfocus == 2) || (dlg == 7 && tdel.empty()))) return pre + "\x1b[?25l" + flush(full);

    return pre + "\x1b[?25l" + flush(full) + "\x1b[0m\x1b[" + std::to_string(cy + 1) + ";" + std::to_string(cx + 1) + "H" + (cursor_was == "off" ? "" : "\x1b[?25h");
}

// ---- keys ------------------------------------------------------------------------
void Tui::input(const char* d, size_t n) {
    bool asleep = !c.saver.empty();
    c.poke();
    if (asleep) return;  // that key only woke it
    if (c.locked) {  // /lock: the box takes every key
        for (size_t i = 0; i < n; i++) {
            unsigned char ch = d[i];
            if (!esc.empty()) {  // a sequence (arrows, a paste's markers): nothing here. Alt+D detaches
                esc += (char)ch;
                if (esc == "\x1b" "d") { quit = true, esc.clear(); continue; }
                if (esc.size() == 2 && ch != '[' && ch != 'O') esc.clear();
                else if (esc.size() > 2 && (ch >= 0x40 || esc.size() > 16)) esc.clear();
            } else if (ch == 0x1b) esc = "\x1b";
            else if (ch == '\r' || ch == '\n') { std::string p; p.swap(lockp); c.unlock(p); }
            else if (ch == 0x7f || ch == 8) { while (!lockp.empty() && ((unsigned char)lockp.back() & 0xc0) == 0x80) lockp.pop_back(); if (!lockp.empty()) lockp.pop_back(); }
            else if (ch == 0x15) lockp.clear();  // Ctrl+U
            else if (ch == 0x1a || ch == 0x04) quit = true;  // Ctrl+Z, Ctrl+D: detach
            else if (ch >= 0x20 && lockp.size() < 256) lockp += (char)ch;
        }
        if (esc == "\x1b") {  // a lone Esc: the screensaver (with nothing typed), else the box empties
            esc.clear();
            if (lockp.empty()) c.saver_start(c.opt("screensaver", "saver"));
            lockp.clear();
        }
        return;
    }
    lockp.clear();
    std::string was = line;
    Buffer* at = c.active;
    flash.clear();
    for (size_t i = 0; i < n; i++) {
        char ch = d[i];
        if (dlg && esc.empty() && ch != 0x1b && saved.empty() && (unsigned char)ch < 0x80) { dialog(std::string(1, ch)); continue; }
        if (dlg && !saved.empty() && saved.size() + 1 >= (size_t)((unsigned char)saved[0] < 0xe0 ? 2 : (unsigned char)saved[0] < 0xf0 ? 3 : 4)) { dialog(saved + ch); saved.clear(); continue; }
        if (!esc.empty()) {  // ESC [ ... letter, ESC O letter, or Alt+key
            if (ch == 0x1b) { esc = ch; continue; }
            esc += ch;
            bool csi = esc.size() > 1 && esc[1] == '[';
            if (esc.size() == 2 && (ch == '[' || ch == 'O')) continue;
            if (csi && (unsigned char)ch < 0x40 && esc.size() < 16) continue;
            std::string e;
            e.swap(esc);
            sequence(e.substr(1));
        } else if (ch == 0x1b) esc = ch;
        else {  // UTF-8 comes a byte at a time
            saved += ch;
            unsigned char b0 = saved[0];
            size_t need = b0 < 0xc0 ? 1 : b0 < 0xe0 ? 2 : b0 < 0xf0 ? 3 : 4;
            if (saved.size() < need) continue;
            size_t k = 0;
            uint32_t cp = utf8_next(saved, k);
            saved.clear();
            key(cp);
        }
    }
    // ponytail: a lone Esc at the end of what came is the key, not the start of a sequence
    if (dlg && esc == "\x1b") esc.clear(), dialog("\x1b");
    else if (esc == "\x1b" && pal_on()) esc.clear(), pal_key(0x1b);  // the same for Ctrl+C's palette
    else if (esc == "\x1b") esc.clear(), sugg_sel = -1;  // else it would wait to turn the next key into Alt+that (a "/" typed after it lost)
    if (line != was && c.active == at) c.typed(at, line);  // +typing
    seen = ~c.ver;  // draw the input line again
}

void Tui::swap_panes() {  // Alt+O: type in the other pane
    if (!c.split_buf || c.split_buf == c.active) return;
    c.select(c.split_buf);  // select() swaps them
}

void Tui::step(int d) {  // the tab before or after, past a /fold'ed network's or the console's
    int n = (int)c.bufs.size(), i = 0;
    while (c.bufs[i].get() != c.active) i++;
    for (int k = 0; k < n; k++) {
        Buffer* t = c.bufs[(i = ((i + d) % n + n) % n)].get();
        if (t->type == BT::STATUS || !c.head(t) || !c.head(t)->collapsed) return c.select(t);
    }
}
void Tui::scroll(int d) { move -= d * page; }  // chat() knows how many rows the lines take

// Ctrl+Left / Ctrl+Right, as in a shell: the start of the word at or before the cursor, or the end of the one at or after it. Words
// are letters and digits (anything not ASCII counts as one)
static size_t word_edge(const std::string& s, size_t at, bool right) {
    auto in = [&](size_t i) { unsigned char ch = s[i]; return ch >= 128 || isalnum(ch); };
    if (right) {
        while (at < s.size() && !in(at)) at++;
        while (at < s.size() && in(at)) at++;
    } else {
        while (at > 0 && !in(at - 1)) at--;
        while (at > 0 && in(at - 1)) at--;
    }
    return at;
}
static std::string spec_of(const std::string& s);
void Tui::sequence(const std::string& s) {
    if (!pasted.empty() && s.rfind("[<", 0) != 0) return key(0);  // any key but y: back to edit
    auto left = [&] { if (cur) do cur--; while (cur && ((unsigned char)line[cur] & 0xc0) == 0x80); };
    auto right = [&] { if (cur < line.size()) do cur++; while (cur < line.size() && ((unsigned char)line[cur] & 0xc0) == 0x80); };
    if (s.rfind("[<", 0) == 0) {  // a mouse report: [<button;x;yM (pressed) or m (let go), x and y from 1
        int bt = 0, x = 0, y = 0;
        if (paste || sscanf(s.c_str() + 2, "%d;%d;%d", &bt, &x, &y) != 3 || s.back() != 'M') return;
        if (dlg == 3) return settings_mouse(bt, x - 1, y - 1);
        if (dlg == 4) return keys_mouse(bt, x - 1, y - 1);
        if (dlg == 5) return logs_mouse(bt, x - 1, y - 1);
        if (dlg == 6) return ctx_mouse(bt, x - 1, y - 1);
        if (dlg == 7) return theme_mouse(bt, x - 1, y - 1);
        if (dlg) return;
        if (bt == 2) return ctx_open(x, y);  // a right click: the nick's or the tab's menu
        if (bt == 0 && pal_on() && pal.x0 >= 0 && x - 1 >= pal.x0 && x - 1 < pal.x0 + (pal_more ? 42 : 38) && y - 1 >= pal.y0 && y - 1 < pal.y0 + (pal_more ? 15 : 8)) return pal_mouse(x - 1, y - 1);  // Ctrl+C's palette
        if (bt == 0 && pal_on()) pal_put();  // a click outside it: the pick goes in, then the click does what it does
        if (int i = y - 1 - sugg_box[1]; bt == 0 && i >= 0 && i < sugg_box[3] && x - 1 >= sugg_box[0] && x - 1 < sugg_box[2]) {  // a suggestion: into the line
            std::vector<Sugg> sg;
            if (i += sugg_box[4]; suggest(sg) >= 0 && i < (int)sg.size() && !sg[i].info) sugg_sel = i, sugg_take();
            return;
        }
        if (bt == 64) scroll(-1);
        else if (bt == 65) scroll(1);
        else if (bt == 0 && pane[2] && x - 1 >= pane[0] && x - 1 < pane[2] && y - 1 >= pane[1] && y - 1 < pane[3]) swap_panes();
        else if (Buffer* t = bt == 0 ? tab_at(x, y) : nullptr) c.select(t);
        return;
    }
    if (dlg && s != "[200~" && s != "[201~") return dialog("\x1b" + s);
    if (s != "[A" && s != "OA" && s != "[B" && s != "OB") sugg_sel = -1;
    if (s == "[200~") paste = true;
    else if (s == "[201~") paste = false;
    else if (paste) return;
    else if (s.size() == 2 && (s[0] == '[' || s[0] == 'O') && s[1] >= 'A' && s[1] <= 'D' && pal_on()) {  // arrows pick in the palette
        static const uint32_t AR[] = {PAL_UP, PAL_DOWN, PAL_RIGHT, PAL_LEFT};
        pal_key(AR[s[1] - 'A']);
    } else if ((s == "[5~" || s == "[6~") && pal_on()) pal_key(s[1] == '5' ? PAL_PGUP : PAL_PGDN);  // fewer / more colors
    else if (bound(spec_of(s))) return;
    else if (s == "\x7f" || s == "\b") { size_t e = cur; while (cur && line[cur - 1] == ' ') cur--; while (cur && line[cur - 1] != ' ') cur--; line.erase(cur, e - cur); }  // Alt+Backspace: the word before
    else if (s == "[A" || s == "OA" || s == "[B" || s == "OB") {  // the suggestion list's while it shows, else history
        std::vector<Sugg> sg;
        if (browsing() || suggest(sg) < 0) sg.clear();
        auto pick = [&](int i, int d) { for (i += d; i >= 0 && i < (int)sg.size(); i += d) if (!sg[i].info) return i; return -1; };  // a usage's row can't be taken
        if (!sg.empty()) {
            if (s[1] == 'A') sugg_sel = pick(sugg_sel < 0 ? (int)sg.size() : sugg_sel, -1);  // above the first: none
            else if (int i = pick(sugg_sel, 1); i >= 0) sugg_sel = i;
            return;
        }
        if (hist_tab != c.active->id) hist_tab = c.active->id, hist_at = 0;
        const auto& hist = c.active->sent;
        size_t to = s[1] == 'A' ? std::min(hist_at + 1, hist.size()) : hist_at ? std::min(hist_at - 1, hist.size()) : 0;
        if (to == hist_at) return;
        if (!hist_at) ret = line;
        hist_at = to, line = to ? recalled(hist[hist.size() - to]) : ret, cur = line.size();
    } else if ((s == "[C" || s == "OC" || s == "[D" || s == "OD") && line.empty() && c.active->name == "*guide" && !c.active->srv) c.exec(c.active, s.back() == 'C' ? "/guide next" : "/guide prev");
    else if (std::string sp = spec_of(s); sp == "C-Left" || sp == "C-Right") {
        if (c.ask_buf != c.active || c.ask_web) cur = word_edge(line, cur, sp == "C-Right");  // not in a password asked for: its words don't show
    } else if (s == "[C" || s == "OC") right();
    else if (s == "[D" || s == "OD") left();
    else if (s == "[H" || s == "OH" || s == "[1~" || s == "[7~") cur = 0;
    else if (s == "[F" || s == "OF" || s == "[4~" || s == "[8~") cur = line.size();
    else if (s == "[3~") { size_t a = cur; right(); line.erase(a, cur - a), cur = a; }
}

// the keymap's name for what came after an Esc: "[1;3C" -> "M-Right", "[15~" -> "F5", "x" (Alt+X) -> "M-x"; "" none
static std::string spec_of(const std::string& s) {
    if (s.empty()) return "";
    if (s[0] != '[' && s[0] != 'O') {  // Alt and a key
        unsigned char k = s[0];
        if (s.size() == 1 && (k == 0x7f || k == 8)) return "M-Backspace";
        if (s.size() == 1 && k >= 1 && k <= 26 && k != 9 && k != 10 && k != 13) return std::string("M-C-") + (char)('a' + k - 1);
        return k >= 0x20 ? "M-" + s : "";
    }
    if (s.size() < 2) return "";
    char f = s.back();
    int p1 = 0, p2 = 0;
    if (s[0] == '[') sscanf(s.c_str() + 1, "%d;%d", &p1, &p2);
    int m = p2 > 1 ? p2 - 1 : 0;  // 1 Shift, 2 Alt, 4 Ctrl, 8 Cmd
    std::string pre = std::string(m & 8 ? "D-" : "") + (m & 2 ? "M-" : "");
    static const char* AR[] = {"Up", "Down", "Right", "Left"};
    if (f >= 'A' && f <= 'D') return pre + (m & 4 ? "C-" : "") + (m & 1 ? "S-" : "") + AR[f - 'A'];
    if (f >= 'P' && f <= 'S') return pre + "F" + std::to_string(f - 'P' + 1);
    if (f == 'H') return pre + "Home";
    if (f == 'F') return pre + "End";
    if (f != '~') return "";
    switch (p1) {
    case 1: case 7: return pre + "Home";
    case 4: case 8: return pre + "End";
    case 2: return pre + "Insert";
    case 3: return pre + "Delete";
    case 5: return pre + "PgUp";
    case 6: return pre + "PgDn";
    }
    static const int FK[] = {11, 12, 13, 14, 15, 17, 18, 19, 20, 21, 23, 24};  // F1..F12
    for (int i = 0; i < 12; i++) if (p1 == FK[i]) return pre + "F" + std::to_string(i + 1);
    return "";
}

// a key's action from the keymap, or the first of two keys: true if it was taken
bool Tui::bound(const std::string& sp) {
    if (sp.empty() && chord.empty()) return false;
    auto km = c.keymap();
    if (!chord.empty()) {  // the second key: bound or not, it's taken
        std::string two = chord + ">" + sp;
        chord.clear();
        if (auto it = km.find(two); it != km.end()) action(it->second);
        else flash = key_label(two) + " isn't bound";
        return true;
    }
    for (auto& [k, a] : km) if (chord_split(k).first == sp && !chord_split(k).second.empty()) { chord = sp; return true; }
    auto it = km.find(sp);
    return it != km.end() && action(it->second);
}

bool Tui::action(const std::string& a) {
    int n = 0, sz = (int)c.bufs.size();
    while (n < sz && c.bufs[n].get() != c.active) n++;
    auto at = [&](int i) { return c.bufs[((i % sz) + sz) % sz].get(); };
    if (a.rfind("tab_", 0) == 0) { if (Buffer* t = c.by_num(a.substr(4))) c.select(t); }
    else if (a == "console") c.go_console();
    else if (a == "next_tab" || a == "prev_tab") step(a == "next_tab" ? 1 : -1);
    else if (a == "next_active") {  // the tab with the most for you, the nearest first
        Buffer* best = nullptr;
        for (int i = 1; i < sz; i++) if (at(n + i)->activity > (best ? best->activity : 0)) best = at(n + i);
        if (best) c.select(best);
    } else if (a == "mark_all_read") c.mark_all_read();
    else if (a == "next_server" || a == "prev_server") {  // the top level: server tabs and the console
        int d = a == "next_server" ? 1 : -1;
        for (int i = 1; i < sz; i++) if (at(n + d * i)->type == BT::STATUS || !at(n + d * i)->srv) { c.select(at(n + d * i)); break; }
    } else if (a == "close_tab") c.exec(c.active, "/close");
    else if (a == "copy_input") {  // to the clipboard of the computer you ssh from (OSC 52)
        if (line.empty()) return true;
        size_t chars = 0;
        for (unsigned char ch : line) chars += (ch & 0xc0) != 0x80;
        osc = "\x1b]52;c;" + b64(line) + "\a", flash = "Copied " + std::to_string(chars) + (chars == 1 ? " character" : " characters");
    } else if (a == "color_palette") pal_open();
    else if (a == "scroll_up" || a == "scroll_down") scroll(a == "scroll_up" ? -1 : 1);
    else if (a == "toggle_nicklist") nicklist = !nicklist;
    else if (a == "toggle_topic") topicbar = !topicbar;
    else if (a == "toggle_tabs") tabbar = !tabbar;
    else if (a == "toggle_events") unfold = !unfold;
    else if (a == "toggle_mouse") {  // off: the terminal's own text selection works again (this terminal, until it closes)
        mouse_off = !mouse_off;
        flash = mouse_off ? "Mouse off" : "Mouse on";
    } else if (a == "other_pane") swap_panes();
    else if (a == "keys") open_keys();
    else if (a == "lock") { if (c.lock_on()) c.set_lock(true); else flash = "No lock password yet: /lock sets one"; }
    else if (a == "detach") quit = true;
    else return false;  // the webchat's own (font_*, find_tab)
    stale = true;
    return true;
}

void Tui::key(uint32_t k) {
    if (!pasted.empty()) {  // paste_confirm: y sends them, anything else puts them back to edit
        std::vector<std::string> v;
        v.swap(pasted);
        if (k == 'y' || k == 'Y') for (auto& l : v) c.user_exec(c.active, l);
        else {
            for (auto& l : v) line += (line.empty() ? "" : PASTE_NL) + l;
            cur = line.size();
        }
        return;
    }
    if (k != 9) comp.clear();
    if (sugg_sel >= 0 && !paste && chord.empty() && (k == '\r' || k == '\n' || k == 9)) return sugg_take();
    sugg_sel = -1;
    if (!chord.empty() && !paste) {  // the second of two keys: a letter, or Ctrl and one
        std::string sp;
        if (k >= 1 && k <= 26) sp = std::string("C-") + (char)('a' + k - 1);
        else if (k == '\r' || k == '\n') sp = "Enter";
        else if (k == 0x7f || k == 8) sp = "Backspace";
        else utf8_put(sp, k);
        bound(sp);
        return;
    }
    if (paste && (k == '\r' || k == '\n')) {  // a paste never sends itself: its line breaks wait in the line for Enter
        if (cur >= 3 && line.compare(cur - 3, 3, PASTE_NL) == 0) return;  // \r\n, and empty lines: one break
        if (line.size() < 16000) line.insert(cur, PASTE_NL), cur += 3;
        return;
    }
    if (paste && k == 9) k = ' ';
    if (!paste && pal_on() && pal_key(k)) return;  // Ctrl+C's palette: arrows, Tab, Ctrl+B _ ], Enter, Esc
    if (k >= 0x20 && k != 0x7f && !(k >= 0x80 && k <= 0x9f)) {
        std::string s;
        utf8_put(s, k);
        if (line.size() < (paste ? 16000u : 2000u)) line.insert(cur, s), cur += s.size();
        return;
    }
    if (paste) return;
    if (k >= 1 && k <= 26 && k != 8 && k != 9 && k != 10 && k != 13 && bound(std::string("C-") + (char)('a' + k - 1))) return;
    switch (k) {
    case '\r': case '\n': enter_key(); break;
    case 9: complete(); break;
    case 8: case 0x7f: { size_t e = cur; sequence("[D"); line.erase(cur, e - cur); break; }
    case 5: cur = line.size(); break;   // Ctrl+E
    case 11: line.erase(cur); break;    // Ctrl+K
    case 21: line.erase(0, cur), cur = 0; break;  // Ctrl+U
    case 3:  // Ctrl+C: the color code and its palette (Esc takes it back out); on an empty line, also what it isn't
        if (line.empty()) {
            const std::string hint = "Ctrl+C is the color key (Esc closes its palette): Ctrl+U clears the line; Ctrl+Z, Alt+D or /detach close this terminal (iSekur stays connected)";
            if (c.active->lines.empty() || c.active->lines.back().text != hint) c.print(c.active, LK::INFO, hint);
        }
        pal_open();
        break;
    case 2: case 15: case 22: case 0x1d: case 0x1f:  // bold, reset, reverse, italic, underline
        if (line.size() < 2000) line.insert(cur++, 1, (char)k);
        break;
    }
}

void Tui::enter_key() {
    std::string l;
    l.swap(line);
    cur = hist_at = 0, bottom = -1, skip = move = 0;
    if (c.ask_buf == c.active && !c.ask_web) return c.user_exec(c.active, l);  // what was asked for: even empty (that cancels), never in the history
    if (trim(l).empty()) return;
    std::string t = trim(l), kept = l;
    for (size_t at; (at = kept.find(PASTE_NL)) != std::string::npos;) kept.replace(at, strlen(PASTE_NL), "\n");  // as the webchat keeps it
    c.keep_sent(c.active, kept);
    if (t == "/detach" || t == "/exit") { quit = true; return; }
    if (l.find(PASTE_NL) != std::string::npos) {  // a paste of several lines: each is a message (or a command); more than paste_confirm asks first
        std::vector<std::string> v;
        for (size_t a = 0;;) {
            size_t e = l.find(PASTE_NL, a);
            std::string one = l.substr(a, e == std::string::npos ? e : e - a);
            if (!trim(one).empty()) v.push_back(one);
            if (e == std::string::npos) break;
            a = e + 3;
        }
        if (c.plug_paste(c.active, v) || c.multi_paste(c.active, v)) { c.spoke = true; return; }  // pasteguard: a link instead, no question
        int max = atoi(c.opt("general", "paste_confirm").c_str());
        if (max > 0 && (int)v.size() > max) { pasted = v; return; }
        for (auto& one : v) c.user_exec(c.active, one);
        return;
    }
    if (irc_lower(trim(t)) == "/keys") { open_keys(); return; }
    if (irc_lower(trim(t)) == "/theme") { open_themes(); return; }
    if (irc_lower(trim(t)) == "/logs" && !c.log_dir.empty()) { open_logs(); return; }
    if (std::string lt = irc_lower(trim(t)); lt == "/set" || lt == "/servers") {  // alone: the settings window (/servers: at the first network)
        open_settings(lt == "/servers");
        return;
    }
    if (irc_lower(t).rfind("/plugin", 0) == 0) {  // its window; what was asked, done first
        std::string a = t.substr(t.find(' ') == std::string::npos ? t.size() : t.find(' ')), w = word(a), n = word(a);
        if (!trim(t.substr(1)).empty() && t.find(' ') != std::string::npos) run(t);
        dlg = 1, sel = 0, editing = false;
        for (size_t i = 0; i < PLUGINS.size(); i++) if (PLUGINS[i].name == w || PLUGINS[i].name == n) dlg = 2, of = PLUGINS[i].name, sel = 0;
        return;
    }
    c.user_exec(c.active, l);
}

// what the line could become: the words that fit at the cursor, under the command's usage with the field being typed marked.
// web/index.html suggest() is the same
int Tui::suggest(std::vector<Sugg>& out) const {
    if (paste || c.ask_buf == c.active) return -1;  // a password is not a command
    std::string s = line.substr(0, cur);
    size_t ws = s.rfind(' ') + 1, sp = s.find(' ');
    std::string word = s.substr(ws), lw = irc_lower(word);
    {  // ":smi": emoji shortcodes, in a message or in the text of /me, /msg, /topic...; Tab or Enter puts the emoji in
        bool text = s.empty() || s[0] != '/' || s.rfind("//", 0) == 0 ||
                    (ws && std::string(" me say msg notice topic reply react away quit part kick ").find(" " + irc_lower(s.substr(1, sp - 1)) + " ") != std::string::npos);
        if (text && word.size() > 1 && word[0] == ':') {
            for (auto& [e, n] : emoji_match(word)) out.push_back({e, "  ", n});
            if (!out.empty()) return (int)ws;
        }
    }
    if (s.empty() || s[0] != '/' || s.rfind("//", 0) == 0) return -1;
    const auto yours = c.cfg.find("alias");
    auto cmds = [&](const std::string& typed, bool slash) {
        std::string pfx = irc_lower(typed);
        size_t from = out.size();
        auto add = [&](const std::string& n, const std::string& u, const std::string& sum) { out.push_back({(slash ? "/" : "") + n, (u.empty() ? "" : " " + u) + "  ", sum}); };
        for (bool in : {false, true}) {  // starting with it; none does: containing it ("/stats": tabstats, chanstats)
            auto hit = [&](const std::string& n) { return in ? pfx.size() > 1 && n.find(pfx) != std::string::npos : n.rfind(pfx, 0) == 0; };
            for (auto& k : COMMANDS) {
                if (hit(k.name)) { add(k.name, k.usage, k.summary); continue; }
                for (auto& al : split(k.aliases, ' '))
                    if (!al.empty() && !pfx.empty() && hit(al)) { add(al, k.usage, "/" + std::string(k.name) + ": " + k.summary); break; }
            }
            if (yours != c.cfg.end()) for (auto& [k, v] : yours->second) if (!v.empty() && hit(k)) add(k, "", "alias: " + perform_show(v));
            if (out.size() > from) break;
        }
        // the one typed out first: Tab on "/lock" is /lock, not /lockdown
        std::stable_partition(out.begin() + (long)from, out.end(), [&](const Sugg& g) { return g.word.substr(slash) == pfx; });
    };
    if (sp == std::string::npos) { cmds(s.substr(1), true); return 0; }  // "/jo"
    std::string cmd = irc_lower(s.substr(1, sp - 1)), arg = s.substr(sp + 1), first = arg.substr(0, arg.find(' '));
    const CmdInfo* nk = find_command(cmd);
    std::string usage = nk ? nk->usage : "", name = nk ? nk->name : "";
    Buffer* b = c.active;
    Server* sv = b->srv;
    size_t wi = (size_t)std::count(arg.begin(), arg.end(), ' ');  // the argument being typed, 0 the first
    auto is_chan = [&](const std::string& w) { return sv && !w.empty() && sv->chantypes.find(w[0]) != std::string::npos; };
    const UsageAt ua = usage_at(usage, arg);
    auto hint = [&] {  // the usage over the rows that can be picked, the field being typed marked in it ("/kick #chan al": nick)
        if (ua.at.empty() || usage.empty()) return;
        Sugg h{"/" + cmd, " " + usage + "  ", nk ? nk->summary : "", false, true, ua.at, ua.bad};
        for (auto& [x, y] : h.at) x++, y++;  // sep starts with a space
        out.insert(out.begin(), h);
    };
    // "/part ", "/mode #", "/msg #is": the network's channels, this tab's first. /join: those you're not in; /mode: those
    // where you can set modes (more than voice); /part: any tab
    if (sv && !usage.empty()) {
        std::vector<std::string> u;
        for (auto& x : split(usage.substr(0, usage.find(" | ")), ' ')) if (!x.empty()) u.push_back(x);
        bool want = word.empty() ? (name == "mode" ? !wi : name != "kick" && wi < u.size() && u[wi].find("#channel") != std::string::npos)
                                 : is_chan(word) && (usage.find("#channel") != std::string::npos || usage.find("target") != std::string::npos);
        auto chan = [&](Buffer* x) {
            if (x->srv != sv || x->type != BT::CHANNEL || irc_lower(x->name).rfind(lw, 0) != 0) return;
            if (name == "join" ? x->joined : !x->joined && name != "part") return;
            if (name == "mode" && !wi) {
                auto me = x->nicks.find(irc_lower(sv->nick));
                if (me == x->nicks.end() || me->second.prefix.empty() || me->second.prefix[0] == '+') return;
            }
            out.push_back({x->name, "  ", x == b ? "(this tab)" : ""});
        };
        if (want) {
            chan(b);
            for (auto& x : c.bufs) if (x.get() != b) chan(x.get());
            if (out.size() == 1 && irc_lower(out[0].word) == lw) out.clear();  // typed out already: Up is history's
            if (!out.empty()) return hint(), (int)ws;
        }
    }
    bool mode_nick = false;  // "/mode +o al", "/mode #chan +b al": nicks after modes that take one
    if (name == "mode") {
        std::vector<std::string> a;
        for (auto& x : split(arg, ' ')) if (!x.empty()) a.push_back(x);
        size_t m = !first.empty() && (first[0] == '+' || first[0] == '-') ? 0 : 1;  // where the modes are
        mode_nick = wi > m && m < a.size() && a[m].find_first_of("qaohvb") != std::string::npos;
    }
    if (wi && is_chan(first)) if (Buffer* x = c.find(sv, first)) b = x;  // "/kick #chan al": that channel's nicks
    if (sv && !word.empty() && !usage.empty() && (mode_nick || nick_arg(usage, wi, first))) {  // the tab's own; without a nicklist (the server tab, a query) the network's
        std::string me = irc_lower(sv->nick);
        std::set<std::string> seen;
        auto add = [&](const std::string& l, const std::string& n, const std::string& where) { if (l != me && seen.insert(l).second) out.push_back({n, "  ", where}); };
        auto scan = [&](Buffer* x) {
            for (auto i = x->nicks.lower_bound(lw); i != x->nicks.end() && i->first.rfind(lw, 0) == 0; ++i) add(i->first, i->second.nick, x == b ? "" : x->name);
            if (std::string q = irc_lower(x->name); x->type == BT::QUERY && q[0] != '*' && q.rfind(lw, 0) == 0) add(q, x->name, x == b ? "" : "query");
        };
        scan(b);
        if (out.size() > 1) {  // those you talk with first, then by name
            auto rk = nick_rank(*b);
            auto key = [&](const Sugg& g) { auto r = rk.find(irc_lower(g.word)); return r == rk.end() ? LLONG_MAX : r->second; };
            std::stable_sort(out.begin(), out.end(), [&](auto& x, auto& y) { return key(x) < key(y); });
        }
        if (b->type != BT::CHANNEL) for (auto& x : c.bufs) if (x->srv == sv && x.get() != b) scan(x.get());
        if (!out.empty()) return hint(), (int)ws;
    }
    if (name == "set" && wi) {  // "/set cursor b": what it is now and what it is, for as long as the value is typed; under them the values it takes
        std::string key = first, sec = "general";
        if (size_t dot = key.rfind('.'); dot != std::string::npos) sec = key.substr(0, dot), key = key.substr(dot + 1);
        const Key* k = key_info(sec, key);
        if (!k) return -1;
        auto cs = c.cfg.find(sec);
        bool set = cs != c.cfg.end() && cs->second.count(k->key) && !cs->second.at(k->key).empty();
        std::string now = c.opt(sec, k->key);
        out.push_back({first, " = ", k->secret ? (set ? "********" : "(not set)") : set ? key_show(*k, now) : *k->def ? std::string(k->def) + "  (default)" : "(not set)", false, true});
        if (*k->help) out.push_back({"", "  ", k->help, false, true});
        size_t info = out.size();
        if (wi == 1 && !k->secret && k->choices && strcmp(k->choices, "wifi"))  // a one-word value
            for (auto& o : strcmp(k->choices, "theme") ? split(k->choices, ' ') : theme_names())
                if (!o.empty() && irc_lower(o).rfind(lw, 0) == 0) out.push_back({o, "  ", o == now ? "(current)" : "", true});
        return out.size() > info ? (int)ws : -2;
    }
    if (name == "setname") {  // like a /set value: the usage and the real name now, for as long as the name is typed
        std::string now = sv ? c.opt("server." + sv->name, "realname") : "";  // what the server got at connect, unless a channel's nicklist knows newer
        for (auto& x : c.bufs)
            if (auto e = sv && x->srv == sv ? x->nicks.find(irc_lower(sv->nick)) : x->nicks.end(); e != x->nicks.end() && !e->second.realname.empty()) now = e->second.realname;
        out.push_back({"/" + cmd, " " + usage + "  ", nk->summary, false, true});
        if (!now.empty()) out.push_back({"real name", " = ", now, false, true});
        return -2;
    }
    if (!wi) {
        if (name == "set") {  // the settings containing what's typed, those starting with it (general's by their bare name too) first
            auto add = [&](const std::string& sec, const Key& k) {
                std::string n = sec + "." + k.key;
                if (irc_lower(n).find(lw) != std::string::npos) out.push_back({n, " = ", key_show(k, c.opt(sec, k.key))});
            };
            for (auto& k : KEYS) if (strcmp(k.sec, "server")) add(k.sec, k);
            for (auto& x : c.servers) for (auto& k : KEYS) if (!strcmp(k.sec, "server")) add("server." + x->name, k);
            std::stable_partition(out.begin(), out.end(), [&](const Sugg& g) { return g.word.rfind(lw, 0) == 0 || g.word.rfind("general." + lw, 0) == 0; });
            return (int)ws;
        }
        if (name == "theme") {  // installed themes containing what's typed
            for (auto& n : theme_names()) if (irc_lower(n).find(lw) != std::string::npos) out.push_back({n, "  ", n == c.theme.name ? "(current)" : ""});
            if (!lw.empty() && std::string("update").rfind(lw, 0) == 0) out.push_back({"update", "  ", "the catalog's themes you have, to their newest version"});
            return (int)ws;
        }
        if (name == "help") return cmds(arg, false), (int)ws;
        if (!nk && yours != c.cfg.end())  // "/hi ": what your alias does
            if (auto v = yours->second.find(cmd); v != yours->second.end() && !v->second.empty()) return out.push_back({"/" + cmd, "  ", "alias: " + perform_show(v->second), false, true}), -2;
    }
    // the fixed words that fit here ("on", "del", "-tls"), then the names iSekur knows (networks, aliases, plugins...)
    for (auto& o : ua.opts) out.push_back({o, "  ", ""});
    if (nk) {
        std::vector<std::string> before;
        for (auto& x : split(arg.substr(0, arg.size() - word.size()), ' ')) if (!x.empty()) before.push_back(x);
        for (auto& [n, note] : c.arg_names(b, name, before)) if (irc_lower(n).rfind(lw, 0) == 0) out.push_back({n, "  ", note});
    }
    if (out.size() == 1 && irc_lower(out[0].word) == lw) out.clear();  // typed out already: Up is history's
    bool some = !out.empty();
    if (nk && usage.empty() && !wi) out.push_back({"/" + cmd, "  ", nk->summary, false, true});  // takes nothing
    else hint();
    return some ? (int)ws : out.empty() ? -1 : -2;
}

// where the text a completion replaces ends: the cursor, or further when what follows is the rest of the same word ("/jo|in"),
// and the space after it when the completion brings its own
size_t Tui::taken_to(size_t from, const std::string& w) const {
    size_t e = std::min(line.find(' ', cur), line.size());
    if (irc_lower(w).rfind(irc_lower(line.substr(from, e - from)), 0) != 0) e = cur;  // other text: it stays
    return e < line.size() && line[e] == ' ' && !w.empty() && w.back() == ' ' ? e + 1 : e;
}

bool Tui::browsing() const {
    const auto& hist = c.active->sent;
    return hist_at && hist_tab == c.active->id && hist_at <= hist.size() && line == recalled(hist[hist.size() - hist_at]);
}

void Tui::sugg_take() {  // the highlighted suggestion into the line, without sending it
    std::vector<Sugg> sg;
    int from = suggest(sg), i = std::exchange(sugg_sel, -1);
    if (from < 0 || i < 0 || i >= (int)sg.size() || sg[i].info) return;
    std::string w = clean(sg[i].word) + (sg[i].last ? "" : " ");
    line.replace(from, taken_to(from, w) - from, w), cur = from + w.size(), comp.clear();
}

void Tui::complete() {
    const bool again = !comp.empty();  // Tab once more: the next one, over the last
    if (!again) {
        size_t st = cur;
        while (st && line[st - 1] != ' ') st--;
        std::vector<Sugg> sg;
        if (int from = suggest(sg); from >= 0) {  // a command, its next word, a setting, an emoji
            st = from;
            for (auto& g : sg) if (!g.info) comp.push_back(g.word + (g.last ? "" : " "));
        } else if (std::string w = irc_lower(line.substr(st, cur - st)); !w.empty()) {
            auto add = [&](const std::string& n, const std::string& end) { if (irc_lower(n).rfind(w, 0) == 0) comp.push_back(n + end); };
            std::string sfx = c.opt("general", "complete_suffix");  // "bob: " at the start of a line
            sfx = sfx == "off" ? " " : sfx + " ";
            auto rk = nick_rank(*c.active);  // those you talk with first, then by name
            auto key = [&](const std::string& n) { auto i = rk.find(irc_lower(n)); return std::make_pair(i == rk.end() ? LLONG_MAX : i->second, irc_lower(n)); };
            std::vector<std::string> ns;
            for (auto& [k, e] : c.active->nicks) if (!c.active->srv || e.nick != c.active->srv->nick) ns.push_back(e.nick);
            std::sort(ns.begin(), ns.end(), [&](auto& x, auto& y) { return key(x) < key(y); });
            for (auto& n : ns) add(n, st ? " " : sfx);
            if (line[0] != '/' || line.rfind("//", 0) == 0 || line.rfind("/me ", 0) == 0) {  // in a message, not in a command that takes other channels: this one first
                if (c.active->type == BT::CHANNEL) add(c.active->name, " ");
                for (auto& b : c.bufs) if (b->type == BT::CHANNEL && b->srv == c.active->srv && b.get() != c.active) add(b->name, " ");
            }
        }
        if (comp.empty()) return;
        comp_at = 0, comp_start = st;
    } else comp_at = (comp_at + 1) % comp.size();
    std::string w = clean(comp[comp_at]);
    line.replace(comp_start, (again ? cur : taken_to(comp_start, w)) - comp_start, w), cur = comp_start + w.size();
}

// ---- the /plugin window -----------------------------------------------------------------
std::vector<const Key*> Tui::keys() const {
    std::vector<const Key*> v;
    for (auto& k : KEYS) if (of == k.sec) v.push_back(&k);
    return v;
}
void Tui::run(const std::string& cmd) {  // as typed in the console tab; its answer under the window
    Buffer* h = c.home;
    long long from = h->added;
    c.exec(h, cmd);
    said = h->added > from ? (h->lines.back().kind == LK::ERROR ? "!" : "") + clean(h->lines.back().text) : "";
}
void Tui::dialog(const std::string& k) {  // a key: a character, or "\x1b" and its sequence
    if (dlg == 3) return settings_key(k);
    if (dlg == 4) return keys_key(k);
    if (dlg == 5) return logs_key(k);
    if (dlg == 6) return ctx_key(k);
    if (dlg == 7) return theme_key(k);
    auto ks = keys();
    size_t n = dlg == 1 ? PLUGINS.size() : ks.size();
    bool up = k == "\x1b[A" || k == "\x1bOA", down = k == "\x1b[B" || k == "\x1bOB", enter = k == "\r" || k == "\n";
    bool back = k == "\x7f" || k == "\b", del = k == "\x1b[3~";
    if (editing) {
        if (enter) editing = false, run("/plugin set " + of + " " + ks[sel]->key + " " + (edit.empty() ? "\"\"" : edit));
        else if (k == "\x1b" || k == "\x03") editing = false;
        else if (back) { while (!edit.empty() && ((unsigned char)edit.back() & 0xc0) == 0x80) edit.pop_back(); if (!edit.empty()) edit.pop_back(); }
        else if (k == "\x15") edit.clear();
        else if ((unsigned char)k[0] >= 0x20 && k[0] != 0x7f && edit.size() < 200) edit += k;
        return;
    }
    if (k == "\x03" || (dlg == 1 && (k == "\x1b" || k == "q" || k == "\x1b[D"))) { dlg = 0, said.clear(); return; }
    if (dlg == 2 && (k == "\x1b" || k == "q" || k == "\x1b[D")) {
        for (size_t i = 0; i < PLUGINS.size(); i++) if (PLUGINS[i].name == of) sel = i;
        dlg = 1, said.clear();
        return;
    }
    if (up && sel) sel--;
    else if (down && sel + 1 < n) sel++;
    else if (dlg == 1 && k == " ") run(std::string("/plugin ") + (c.on(PLUGINS[sel].name, "enabled") ? "disable " : "enable ") + PLUGINS[sel].name);
    else if (dlg == 1 && (enter || k == "\x1b[C")) dlg = 2, of = PLUGINS[sel].name, sel = 0, said.clear();
    else if (dlg == 2 && n && (enter || k == " ")) {
        const Key* key = ks[sel];
        if (key->choices) {  // the next one
            auto ch = split(key->choices, ' ');
            auto it = std::find(ch.begin(), ch.end(), c.opt(of, key->key));
            run("/plugin set " + of + " " + key->key + " " + ch[it == ch.end() ? 0 : (it - ch.begin() + 1) % ch.size()]);
        } else editing = true, edit = c.opt(of, key->key);
    } else if (dlg == 2 && n && (del || back)) run("/plugin set " + of + " " + ks[sel]->key);
    else if (dlg == 2 && k.size() == 1 && k[0] >= '1' && k[0] <= '9') {
        auto a = c.panel(of).actions;
        if ((size_t)(k[0] - '1') < a.size()) run(trim("/plugin " + of + " " + a[k[0] - '1'].second));
    }
}
void Tui::draw_dialog(int& cx, int& cy) {
    const Theme& T = c.theme;
    Style def = T.get("default"), box = over(T.get("menu", "tabbar"), def), bd = over(T.get("menu_border", "separator"), box), hi = over(T.get("menu_sel", "tab_active"), box);
    Style dim = box, err = over(T.get("error"), box);
    dim.attr |= A_DIM;
    auto ks = keys();
    Panel pn = dlg == 2 ? c.panel(of) : Panel{};
    std::vector<std::string> top = pn.lines;
    if (!pn.actions.empty()) {
        std::string a;
        for (size_t i = 0; i < pn.actions.size(); i++) a += (i ? "   " : "") + std::to_string(i + 1) + " " + pn.actions[i].first;
        top.push_back(a);
    }
    size_t n = dlg == 1 ? PLUGINS.size() : ks.size();
    int W = std::min(w - 2, 78), x0 = (w - W) / 2, x1 = x0 + W;
    if (h < 14) top.clear();  // a small terminal: the rows first
    int fixed = 2 + (int)top.size() + (top.empty() ? 0 : 1) + 2, rows = std::max(1, std::min((int)n, h - 1 - fixed)), H = rows + fixed, y0 = std::max(0, (h - 1 - H) / 2);
    int first = std::clamp((int)sel - rows / 2, 0, std::max(0, (int)n - rows));
    for (int y = y0; y < y0 + H && y < h; y++) {
        if (x0 > 0 && !g[y * w + x0].ch) g[y * w + x0 - 1] = {' ', def};  // never half a wide character beside it
        if (x1 < w && !g[y * w + x1].ch) g[y * w + x1] = {' ', def};
        fill(x0, y, x1, box);
        put(x0, y, x1, "│", bd), put(x1 - 1, y, x1, "│", bd);
    }
    std::string bar;
    for (int i = 0; i < W - 2; i++) bar += "─";
    put(x0, y0, x1, "┌" + bar + "┐", bd), put(x0, y0 + H - 1, x1, "└" + bar + "┘", bd);
    put(x0 + 2, y0, x1 - 2, dlg == 1 ? " Plugins " : " Plugins · " + of + " ", hi);
    int y = y0 + 1;
    for (auto& l : top) put(x0 + 2, y++, x1 - 2, l, box);
    if (!top.empty()) y++;
    for (int r = first; r < first + rows && r < (int)n; r++, y++) {
        bool on_row = r == (int)sel;
        Style st = on_row ? hi : box;
        if (on_row) fill(x0 + 1, y, x1 - 1, st);
        if (dlg == 1) {
            bool en = c.on(PLUGINS[r].name, "enabled");
            put(x0 + 2, y, x1 - 1, en ? "● on " : "○ off", st);
            put(x0 + 8, y, x1 - 1, PLUGINS[r].name, st);
            put(x0 + 21, y, x1 - 2, PLUGINS[r].desc, on_row ? st : dim);
        } else {
            const Key* k = ks[r];
            auto s = c.cfg.find(of);
            bool own = s != c.cfg.end() && s->second.count(k->key) && !s->second.at(k->key).empty();
            put(x0 + 2, y, x1 - 1, k->key, st);
            std::string v = on_row && editing ? edit : c.opt(of, k->key);
            int vx = put(x0 + 13, y, x1 - 2, v.empty() ? "not set" : v, own || (on_row && editing) ? st : on_row ? st : dim);
            if (on_row && editing) cx = std::min(vx, x1 - 2), cy = y;
        }
    }
    y = y0 + H - 3;
    std::string help = dlg == 1 ? "↑↓ choose · Space on/off · Enter settings · Esc close"
                     : editing ? "type the value · Enter save · Esc cancel · empty: the default"
                               : (ks.empty() || !*ks[sel]->help ? "" : std::string(ks[sel]->help) + " · ") + "Enter change · Del default · Esc back";
    put(x0 + 2, y, x1 - 2, help, dim);
    if (!said.empty()) put(x0 + 2, y + 1, x1 - 2, said[0] == '!' ? said.substr(1) : said, said[0] == '!' ? err : box);
}


// ---- /set's window (and /servers'): every setting, as iSekur's -------------------------------
//   categories at the left with how many keys each has, the keys at the right under their group's name,
//   a search on top; the board keeps a setting as it is set, so there is nothing to save
namespace {
struct SCat { std::string id, label; int n, indent; bool bold; };
struct SView { std::vector<SetRow> all; std::vector<SCat> cats; std::vector<const SetRow*> rows; };
}
static bool set_in(const SetRow& r, const std::string& cat) {
    if (cat.empty()) return true;
    if (cat == "general") return r.cat.rfind("general/", 0) == 0;
    if (cat.rfind("server.", 0) == 0 && cat.find('/') == std::string::npos) return r.cat.rfind(cat + "/", 0) == 0;
    return r.cat == cat;
}
static bool set_bool(const SetRow& r) {
    auto& c = r.choices;
    return c.size() == 2 && ((c[0] == "on" && c[1] == "off") || (c[0] == "off" && c[1] == "on") || (c[0] == "true" && c[1] == "false") || (c[0] == "false" && c[1] == "true"));
}
static std::string set_eff(const SetRow& r) { return r.val.empty() ? r.def : r.val; }
static void set_view(Core& c, std::string& cat, const std::string& q, SView& v) {
    v.all = c.setting_rows();
    auto hit = [&](const SetRow& r) {
        if (q.empty()) return true;
        return irc_lower(r.key + " " + (r.secret ? "" : r.val) + " " + r.help + " " + r.head).find(irc_lower(q)) != std::string::npos;
    };
    std::vector<std::string> glob, nets, others;  // each in the order first seen
    auto add = [](std::vector<std::string>& l, const std::string& x) { if (std::find(l.begin(), l.end(), x) == l.end()) l.push_back(x); };
    int total = 0;
    for (auto& r : v.all) {
        if (!hit(r)) continue;
        total++;
        if (r.cat.rfind("general/", 0) == 0) add(glob, r.cat);
        else if (r.cat.rfind("server.", 0) == 0) add(nets, r.cat.substr(0, r.cat.find('/')));
        else add(others, r.cat);
    }
    auto count = [&](const std::string& id) { int n = 0; for (auto& r : v.all) n += hit(r) && set_in(r, id); return n; };
    v.cats.clear();
    v.cats.push_back({"", "All", total, 0, true});
    if (!glob.empty()) v.cats.push_back({"general", "Global", count("general"), 0, true});
    for (auto& g : glob) v.cats.push_back({g, g.substr(8), count(g), 2, false});
    for (auto& n : nets) {
        v.cats.push_back({n, "\xe2\x86\x92 " + n.substr(7), count(n), 0, true});
        if (cat == n || cat.rfind(n + "/", 0) == 0) {  // the open network's groups
            std::vector<std::string> kids;
            for (auto& r : v.all) if (hit(r) && r.cat.rfind(n + "/", 0) == 0) add(kids, r.cat);
            for (auto& k : kids) v.cats.push_back({k, k.substr(k.find('/') + 1), count(k), 4, false});
        }
    }
    for (auto& o : others) v.cats.push_back({o, o == "web" ? "Web" : o == "bnc" ? "BNC" : o, count(o), 0, true});
    if (std::none_of(v.cats.begin(), v.cats.end(), [&](const SCat& k) { return k.id == cat; })) cat.clear();
    v.rows.clear();
    for (auto& r : v.all) if (hit(r) && set_in(r, cat)) v.rows.push_back(&r);
}

void Tui::draw_settings(int& cx, int& cy) {
    const Theme& T = c.theme;
    Style def = T.get("default"), bs = over(T.get("menu", "nicklist"), def), ls = over(T.get("menu_border", "separator"), bs), hs = bs, dim = over(T.get("timestamp", "menu"), bs),
          sl = over(T.get("menu_sel", "tab_active"), bs), keyst = over(T.get("set_key", "info"), bs), val = over(T.get("set_value", "input"), bs), secst = over(T.get("info", "menu"), bs),
          mark = bs, err = over(T.get("error"), bs);
    for (Style* st : {&ls, &dim, &keyst, &val, &secst}) st->bg = bs.bg;
    mark.fg = over(T.get("input_prompt", "hilight"), bs).fg;
    hs.attr |= A_BOLD;
    int ytop = c.opt("general", "tab_bar_position") == "top" ? 1 + top_rows : 1;  // under the topic and the tab rows
    int bw = std::min(w - 2, 110), bh = std::min(h - 2 - ytop, 34);
    if (bw < 40 || bh < 10) { put(0, h - 2, w, "The terminal is too small for the settings window (Esc closes it)", err); return; }
    int x0 = (w - bw) / 2, y0 = ytop + (h - 2 - ytop - bh) / 2, x1 = x0 + bw, y1 = y0 + bh - 1, nav = 26;
    SView v;
    set_view(c, scat, sq, v);
    for (int y = ytop; y < h - 2; y++) fill(0, y, w, def);  // the chat behind it gives way, the bars stay
    for (int y = y0; y <= y1; y++) {
        fill(x0, y, x1, bs);
        put(x0, y, x1, "│", ls), put(x1 - 1, y, x1, "│", ls);
    }
    std::string bar;
    for (int i = 0; i < bw - 2; i++) bar += "─";
    put(x0, y0, x1, "┌" + bar + "┐", ls), put(x0, y1, x1, "└" + bar + "┘", ls);
    put(x0 + 2, y0, x1 - 2, " Settings ", hs);
    // the search
    int sx = put(x0 + 2, y0 + 1, x1 - 2, "/ ", mark);
    if (sq.empty() && !ssearch) put(sx, y0 + 1, x1 - 2, "search: type / to search every key and value", dim);
    else sx = put(sx, y0 + 1, x1 - 2, sq, keyst);
    int lh = bh - 7, ly = y0 + 3;
    sgeo[0] = x0, sgeo[1] = y0, sgeo[2] = nav, sgeo[3] = ly, sgeo[4] = lh, sgeo[5] = 1;
    {  // the two keys that leave the window, at the right of the search line
        std::string bk = "b: backup \xc2\xb7 R: restore";
        int bx = x1 - 2 - 22;
        if (bx > sx + (int)sq.size() + 4 && bx > x0 + 46) put(bx, y0 + 1, x1 - 2, bk, dim);
    }
    for (int y = ly; y < ly + lh; y++) put(x0 + nav, y, x1, "│", ls);
    // the categories
    size_t at = 0;
    for (size_t i = 0; i < v.cats.size(); i++) if (v.cats[i].id == scat) at = i;
    if (at < sctop) sctop = at;
    if (at >= sctop + lh) sctop = at - lh + 1;
    for (int r = 0; r < lh && sctop + r < v.cats.size(); r++) {
        auto& k = v.cats[sctop + r];
        bool cur = sctop + r == at;
        Style st = cur && sfocus == 0 ? sl : cur || k.bold ? hs : bs;
        if (cur && sfocus == 0) fill(x0 + 1, ly + r, x0 + nav, st);
        put(x0 + 2 + k.indent, ly + r, x0 + nav - 5, k.label, st);
        std::string n = std::to_string(k.n);
        put(x0 + nav - 2 - (int)n.size(), ly + r, x0 + nav, n, cur && sfocus == 0 ? st : dim);
    }
    // the keys, a heading where the group changes
    if (sel >= v.rows.size()) sel = v.rows.empty() ? 0 : v.rows.size() - 1;
    struct DL { const SetRow* r; std::string head; };
    std::vector<DL> dl;
    sline.clear();
    std::string last;
    size_t selline = 0;
    for (size_t i = 0; i < v.rows.size(); i++) {
        std::string hd = v.rows[i]->head;
        for (size_t p; (p = hd.find("\xe2\x87\xa2")) != std::string::npos;) hd.replace(p, 3, "\xe2\x86\x92");
        if (hd != last) dl.push_back({nullptr, hd}), last = hd;
        if (i == sel) selline = dl.size();
        dl.push_back({v.rows[i], ""});
    }
    for (size_t i = 0, row = 0; i < dl.size(); i++) sline.push_back(dl[i].r ? (int)row++ : -1);
    if (selline < stop) stop = selline > 0 && !dl[selline - 1].r ? selline - 1 : selline;  // its group's heading with it
    if (selline >= stop + lh) stop = selline - lh + 1;
    if (stop > 0 && stop >= dl.size()) stop = 0;
    int kx = x0 + nav + 2, vx = kx + 26, xr = x1 - 2;
    for (int r = 0; r < lh && stop + r < dl.size(); r++) {
        auto& d = dl[stop + r];
        int y = ly + r;
        if (!d.r) { put(kx, y, xr, d.head, secst); continue; }
        bool on_row = stop + r == selline && sfocus == 1;
        Style ks = on_row ? sl : keyst, vs = on_row ? sl : val, ds = on_row ? sl : dim;
        if (on_row) fill(x0 + nav + 1, y, x1 - 1, sl);
        put(kx, y, vx - 1, d.r->key, ks);
        const SetRow& s = *d.r;
        if (on_row && editing) {
            std::string shown = s.secret ? std::string(edit.size(), '*') : edit;
            int ex = put(vx, y, xr, shown, vs);
            cx = std::min(ex, xr), cy = y;
        } else if (s.secret) put(vx, y, xr, s.val.empty() ? "(not set)" : "\xe2\x80\xa2\xe2\x80\xa2\xe2\x80\xa2\xe2\x80\xa2\xe2\x80\xa2\xe2\x80\xa2", s.val.empty() ? ds : vs);
        else if (set_bool(s)) {
            std::string e = set_eff(s);
            bool o = e == "on" || e == "true";
            Style m = on_row ? sl : mark;
            int nx = put(vx, y, xr, o ? "\xe2\x97\x8f " : "\xe2\x97\x8b ", o ? m : ds);
            nx = put(nx, y, xr, e.empty() ? "off" : e, o ? vs : ds);
            if (s.val.empty()) nx = put(nx, y, xr, s.def.empty() && s.sec.rfind("server.", 0) == 0 ? "  (Global)" : "  (default)", ds);
            if (on_row) put(nx + 2, y, xr, "Space: switch", ds);
        } else if (!s.val.empty()) put(put(vx, y, xr, s.val, vs), y, xr, on_row && !s.choices.empty() ? "   Space: next" : "", ds);
        else put(vx, y, xr, !s.def.empty() ? "default: " + s.def : "(not set)", ds);
    }
    if (v.rows.empty()) put(kx, ly, xr, sq.empty() ? "Nothing here" : "No setting matches", dim);
    // under the list: what was done, or what the key is; then the keys
    std::string help = editing ? "type the value \xc2\xb7 Enter: apply \xc2\xb7 Esc: cancel \xc2\xb7 empty: the default"
                     : ssearch ? "type to search \xc2\xb7 Enter: keep the filter \xc2\xb7 Esc: clear it"
                               : (scat.rfind("server.", 0) == 0 ? std::string("c: connect \xc2\xb7 r: rename \xc2\xb7 x: delete \xc2\xb7 n: new server \xc2\xb7 e Enter: edit \xc2\xb7 d: default \xc2\xb7 q: close")
                                                  : std::string("\xe2\x86\x91\xe2\x86\x93: move \xc2\xb7 e Enter: edit \xc2\xb7 Space: on/off, next choice \xc2\xb7 d: default \xc2\xb7 /: search \xc2\xb7 q: close"));
    std::string note = !said.empty() ? (said[0] == '!' ? said.substr(1) : said) : sel < v.rows.size() && !editing ? v.rows[sel]->help : "";
    put(x0 + 2, y1 - 2, x1 - 2, note, !said.empty() && said[0] == '!' ? err : dim);
    put(x0 + 2, y1 - 1, x1 - 2, help, dim);
    if (ssearch) cx = std::min(sx, x1 - 2), cy = y0 + 1;
}

void Tui::settings_key(const std::string& k) {
    bool up = k == "\x1b[A" || k == "\x1bOA", down = k == "\x1b[B" || k == "\x1bOB", left = k == "\x1b[D" || k == "\x1bOD", right = k == "\x1b[C" || k == "\x1bOC";
    bool enter = k == "\r" || k == "\n", back = k == "\x7f" || k == "\b", del = k == "\x1b[3~", esc = k == "\x1b", tab = k == "\t";
    auto pop = [](std::string& s) { while (!s.empty() && ((unsigned char)s.back() & 0xc0) == 0x80) s.pop_back(); if (!s.empty()) s.pop_back(); };
    auto printable = [&] { return !k.empty() && ((unsigned char)k[0] >= 0x20 || (unsigned char)k[0] >= 0x80) && k[0] != 0x7f && k[0] != 0x1b; };
    SView v;
    set_view(c, scat, sq, v);
    if (sel >= v.rows.size()) sel = v.rows.empty() ? 0 : v.rows.size() - 1;
    const SetRow* r = sel < v.rows.size() ? v.rows[sel] : nullptr;
    if (editing) {
        if (enter && r) editing = false, run("/set " + r->sec + "." + r->key + " " + (edit.empty() ? "\"\"" : edit));
        else if (esc || k == "\x03") editing = false;
        else if (back) pop(edit);
        else if (k == "\x15") edit.clear();
        else if (printable() && edit.size() < 200) edit += k;
        return;
    }
    if (ssearch) {
        if (enter) ssearch = false;
        else if (esc || k == "\x03") ssearch = false, sq.clear(), sel = stop = 0;
        else if (back) pop(sq), sel = stop = 0;
        else if (k == "\x15") sq.clear(), sel = stop = 0;
        else if (printable() && sq.size() < 60) sq += k, sel = stop = 0;
        return;
    }
    said.clear();
    if (k == "\x03" || k == "q" || esc) {
        if (esc && !sq.empty()) sq.clear(), sel = stop = 0;
        else dlg = 0;
        return;
    }
    if (k == "/") { ssearch = true; return; }
    if (tab) { sfocus = !sfocus; return; }
    if (k == "b" || k == "R") { dlg = 0, c.select(c.home), c.exec(c.home, k == "b" ? "/backup" : "/restore"); return; }  // its passphrase box opens over the chat: the window gives way, as iSekur's
    if (scat.rfind("server.", 0) == 0 || (r && r->sec.rfind("server.", 0) == 0)) {  // a network's: what to do with it (what can't be undone is only typed for you)
        std::string net = scat.rfind("server.", 0) == 0 ? scat.substr(7, scat.find('/') == std::string::npos ? std::string::npos : scat.find('/') - 7) : r->sec.substr(7);
        if (k == "c") { run("/connect " + net); return; }
        if (k == "n") { dlg = 0, line = "/server ", cur = line.size(); return; }
        if (k == "r") { dlg = 0, line = "/server rename " + net + " ", cur = line.size(); return; }
        if (k == "x") { dlg = 0, line = "/server del " + net, cur = line.size(); return; }
    }
    if (sfocus == 0) {
        size_t at = 0;
        for (size_t i = 0; i < v.cats.size(); i++) if (v.cats[i].id == scat) at = i;
        if (up && at) scat = v.cats[at - 1].id, sel = stop = 0;
        else if (down && at + 1 < v.cats.size()) scat = v.cats[at + 1].id, sel = stop = 0;
        else if (right || enter) sfocus = 1;
        return;
    }
    if (left) { sfocus = 0; return; }
    if (up && sel) sel--;
    else if (down && sel + 1 < v.rows.size()) sel++;
    else if (k == "\x1b[5~") sel = sel > 10 ? sel - 10 : 0;
    else if (k == "\x1b[6~") sel = std::min(sel + 10, v.rows.empty() ? 0 : v.rows.size() - 1);
    else if (!r) return;
    else if (k == "d" || del || back) { if (!r->val.empty()) run("/set " + r->sec + "." + r->key + " \"\""); }
    else if (enter || k == "e" || k == " ") {
        if (r->sec == "wifi" && r->key == "network") { dlg = 0, c.exec(c.home, "/wifi"); return; }  // the picker's: a scan and a password, in the console tab
        if (!r->choices.empty()) {  // the next one
            std::string e = set_eff(*r);
            auto it = std::find(r->choices.begin(), r->choices.end(), e);
            run("/set " + r->sec + "." + r->key + " " + r->choices[it == r->choices.end() ? 0 : (it - r->choices.begin() + 1) % r->choices.size()]);
        } else if (k != " ") editing = true, edit = r->secret ? "" : r->val;
    }
}

// a click picks a category or a key (a second one, or Enter, edits it); the wheel moves
void Tui::settings_mouse(int bt, int x, int y) {
    if (bt == 64 || bt == 65) {
        if (!editing && !ssearch) for (int i = 0; i < 2; i++) settings_key(bt == 64 ? "\x1b[A" : "\x1b[B");
        return;
    }
    if (bt != 0 || editing || !sgeo[5]) return;
    if (y == sgeo[1] + 1) { ssearch = true; return; }  // the search line
    int i = y - sgeo[3];
    if (i < 0 || i >= sgeo[4] || x <= sgeo[0]) return;
    ssearch = false;
    SView v;
    set_view(c, scat, sq, v);
    if (x < sgeo[0] + sgeo[2]) {  // a category
        if (sctop + i < v.cats.size() && v.cats[sctop + i].n) scat = v.cats[sctop + i].id, sel = stop = 0, sfocus = 0;
        return;
    }
    if (stop + i >= sline.size() || sline[stop + i] < 0) return;
    size_t at = sline[stop + i];
    long long now = c.now_ms ? c.now_ms() : 0;
    bool again = sfocus == 1 && sel == at && now - sclick < 500;
    sel = at, sfocus = 1, sclick = now;
    if (again) settings_key("\r");
}

// ---- /keys: the window ---------------------------------------------------------------------------------------------
//   ┌─ Keys ─────────────────────────────────────────┐
//   │ Tabs ──────────────────────────────────────────│
//   │▶ Ctrl + N / Alt + ↓   next tab                 │   Enter or a click: "press the new key for: next tab"
//   │ ↑↓ pick · Enter or click: change · Esc close   │   with Replace, Add, Default, Cancel
//   └────────────────────────────────────────────────┘
// "M-Right" -> {"Alt", "→"}: the keycaps of one key
static std::vector<std::string> key_caps(const std::string& sp) {
    static const std::map<std::string, std::string> NAMES = {{"Right", "\xe2\x86\x92"}, {"Left", "\xe2\x86\x90"}, {"Up", "\xe2\x86\x91"}, {"Down", "\xe2\x86\x93"}, {"BS", "\xe2\x8c\xab"}, {"Backspace", "\xe2\x8c\xab"}, {"Esc", "Esc"}, {" ", "Space"}};
    std::vector<std::string> caps;
    size_t i = 0;
    for (; i + 1 < sp.size() && sp[i + 1] == '-' && sp.size() > i + 2; i += 2)
        caps.push_back(sp[i] == 'M' ? "Alt" : sp[i] == 'C' ? "Ctrl" : sp[i] == 'S' ? "Shift" : sp[i] == 'D' ? "Cmd" : std::string(1, sp[i]));
    std::string k = sp.substr(i);
    auto n = NAMES.find(k);
    if (caps.empty() && k.size() == 1 && isupper((unsigned char)k[0])) caps.push_back("Shift");  // a second key typed as D
    caps.push_back(n != NAMES.end() ? n->second : k.size() == 1 ? std::string(1, (char)toupper((unsigned char)k[0])) : k);
    return caps;
}
static int ucols(const std::string& x) { int n = 0; for (size_t i = 0; i < x.size();) n += cp_width(utf8_next(x, i)); return n; }
static std::vector<std::string> kwrap(const std::string& s, int w) {  // whole words, w columns
    std::vector<std::string> out;
    std::string line;
    for (auto& word : split(s, ' ')) {
        if (!line.empty() && ucols(line) + 1 + ucols(word) > w) out.push_back(line), line.clear();
        line += (line.empty() ? "" : " ") + word;
    }
    if (!line.empty()) out.push_back(line);
    return out;
}
// the spec of a key as it came: a control letter, Alt and a key, or an escape sequence ("" for one that has no name)
static std::string learn_spec(const std::string& k) {
    if (k.size() > 1 && k[0] == 0x1b) return spec_of(k.substr(1));
    if (k.size() != 1) return "";
    unsigned char ch = k[0];
    if (ch == 0x1d) return "C-]";
    if (ch == 0x1f) return "C-_";
    if (ch >= 1 && ch <= 26 && ch != 9 && ch != 10 && ch != 13) return std::string("C-") + (char)('a' + ch - 1);
    return ch >= 0x20 && ch < 0x7f ? k : "";
}

void Tui::open_keys() {
    dlg = 4, ksel = ktop = kbtn = 0, kact.clear(), kmsg.clear(), kgot.clear();
    kr = key_rows(c.keymap());
    while (ksel + 1 < (int)kr.size() && kr[ksel].act.empty()) ksel++;
}

void Tui::draw_keys(int& cx, int& cy) {
    (void)cx, (void)cy;
    const Theme& T = c.theme;
    Style def = T.get("default"), bs = over(T.get("menu", "nicklist"), def), ls = over(T.get("menu_border", "separator"), bs), hs = bs, dim = over(T.get("timestamp", "menu"), bs),
          cap = over(T.get("menu_sel", "tab_active"), bs), grp = over(T.get("hilight", "menu"), bs), ss = cap, er = over(T.get("error"), bs);
    for (Style* st : {&ls, &dim, &grp, &er}) st->bg = bs.bg;
    hs.attr |= A_BOLD, grp.attr |= A_BOLD, cap.attr |= A_BOLD;
    kr = key_rows(c.keymap());
    int n = (int)kr.size(), ytop = c.opt("general", "tab_bar_position") == "top" ? 1 + top_rows : 1;
    int rows = std::max(1, std::min(n, h - 5 - ytop));  // the box is rows + 3 tall, between the bars
    if (ksel < 0 || ksel >= n || kr[ksel].act.empty()) for (ksel = 0; ksel + 1 < n && kr[ksel].act.empty(); ksel++) {}
    auto caps_w = [&](const std::string& sp) {  // one key's caps: " Ctrl "+" B " then " D "
        auto [a, b] = chord_split(sp);
        int wd = b.empty() ? -1 : 4;
        for (auto& half : {a, b})
            if (!half.empty()) for (auto& k : key_caps(half)) wd += ucols(k) + 3;
        return wd;
    };
    int need = 0, dw = 0;  // the widest keycaps and description, for the box's width
    for (auto& r : kr) {
        int wd = 0;
        bool first = true;
        for (auto& sp : split(r.specs, ' ')) wd += caps_w(sp) + (first ? 0 : 3), first = false;
        need = std::max(need, wd), dw = std::max(dw, ucols(r.desc));
    }
    int bw = std::min(w - 2, std::max(need + dw + 7, 52)), x0 = (w - bw) / 2, x1 = x0 + bw;
    ktop = std::max(0, std::min(ktop, n - rows));
    int bh = rows + 3, y0 = std::max(ytop, ytop + (h - 2 - ytop - bh) / 2), capx = x0 + 3, descx = capx + std::min(need, std::max(12, bw - 5 - dw)) + 2, ly = y0 + 1;
    kgeo[0] = x0, kgeo[1] = bw, kgeo[2] = ly, kgeo[3] = rows, kgeo[5] = 1;
    for (int y = ytop; y < h - 2; y++) fill(0, y, w, def);
    std::string bar;
    for (int i = 0; i < bw - 2; i++) bar += "\xe2\x94\x80";
    for (int y = y0; y < y0 + bh; y++) fill(x0, y, x1, bs), put(x0, y, x1, "\xe2\x94\x82", ls), put(x1 - 1, y, x1, "\xe2\x94\x82", ls);
    put(x0, y0, x1, "\xe2\x94\x8c" + bar + "\xe2\x94\x90", ls), put(x0, y0 + bh - 1, x1, "\xe2\x94\x94" + bar + "\xe2\x94\x98", ls);
    put(x0 + 2, y0, x1 - 1, " Keys ", hs);
    for (int i = 0; i < rows && ktop + i < n; i++) {
        auto& r = kr[ktop + i];
        int y = ly + i;
        if (!r.head.empty()) {  // a group: its name and a rule to the edge
            int ex = put(x0 + 2, y, x1 - 2, r.head, grp);
            for (int x = ex + 1; x < x1 - 2; x++) put(x, y, x + 1, "\xe2\x94\x80", ls);
            continue;
        }
        int x = capx;  // the keycaps: " Alt "+" → ", alternatives apart; what doesn't fit before the description is left out
        bool first = true;
        if (r.specs.empty()) put(x, y, descx - 1, "no key", dim);
        for (auto& sp : split(r.specs, ' ')) {
            if (x + caps_w(sp) + (first ? 0 : 3) > descx - 1) break;
            if (!first) x = put(x, y, descx, " / ", dim);
            auto [a, b] = chord_split(sp);
            for (int hh = 0; hh < (b.empty() ? 1 : 2); hh++) {
                if (hh) x = put(x, y, descx, " then ", dim);
                auto caps = key_caps(hh ? b : a);
                for (size_t j = 0; j < caps.size(); j++) {
                    if (j) x = put(x, y, descx, "+", dim);
                    x = put(x, y, descx, " " + caps[j] + " ", cap);
                }
            }
            first = false;
        }
        if (ktop + i == ksel) {  // the row Enter changes
            put(x0 + 1, y, x0 + 2, "\xe2\x96\xb6", hs);
            fill(descx - 1, y, x1 - 1, ss);
            put(descx, y, x1 - 2, r.desc, ss);
        } else put(descx, y, x1 - 2, r.desc, bs);
    }
    put(x0 + 2, y0 + bh - 2, x1 - 2, !kmsg.empty() && kact.empty() ? kmsg : "\xe2\x86\x91\xe2\x86\x93 pick \xc2\xb7 Enter or click: change \xc2\xb7 Esc close", dim);
    if (kact.empty()) return;
    // the box that learns a key: what was pressed, what it takes the key from, and four buttons
    static const char* const BTN[4] = {"Replace", "Add", "Default", "Cancel"};
    std::vector<std::string> info;
    auto say = [&](const std::string& t) { for (auto& l : kwrap(t, 44)) info.push_back(l); };
    say("Press the new key for: " + kdesc);
    info.push_back("");
    std::string spec = kgot.empty() ? "" : kgot[0] + (kgot.size() > 1 ? ">" + kgot[1] : "");
    info.push_back(spec.empty() ? "waiting for a key..." : "New:  " + key_label(spec));
    if (kgot.size() == 1) say("Press a second key for a two-key combo, or Enter to save this one.");
    if (!spec.empty()) {
        std::string first = kgot[0];
        for (auto& r : kr)
            for (auto& sp : split(r.specs, ' ')) {
                auto [a, b] = chord_split(sp);
                if (!r.act.empty() && r.act != kact && (sp == spec || (a == first && b.empty() != (kgot.size() < 2)))) say(key_label(sp) + " is \"" + r.desc + "\" now: it moves here.");
            }
        static const std::set<std::string> TYPING = {"C-b", "C-c", "C-o", "C-v", "C-]", "C-_", "C-u", "C-k", "C-e"};
        if (TYPING.count(first)) say(key_label(first) + (kgot.size() > 1 ? " edits the line now: press it twice for that." : " edits the line now: it won't any more."));
    }
    if (!kmsg.empty()) info.push_back("!" + kmsg);
    info.push_back("");
    say("Enter: save \xc2\xb7 Tab: button \xc2\xb7 Backspace: again \xc2\xb7 Esc: cancel");
    int dwid = std::min(w - 2, 48), dx0 = (w - dwid) / 2, dx1 = dx0 + dwid, dh = 4 + (int)info.size(), dy0 = std::max(ytop, ytop + (h - 2 - ytop - dh) / 2 - 1);
    std::string dbar;
    for (int i = 0; i < dwid - 2; i++) dbar += "\xe2\x94\x80";
    for (int y = dy0; y < dy0 + dh && y < h - 2; y++) fill(dx0, y, dx1, bs), put(dx0, y, dx1, "\xe2\x94\x82", ls), put(dx1 - 1, y, dx1, "\xe2\x94\x82", ls);
    put(dx0, dy0, dx1, "\xe2\x94\x8c" + dbar + "\xe2\x94\x90", ls), put(dx0 + 2, dy0, dx1 - 1, " New key ", hs);
    if (dy0 + dh - 1 < h - 2) put(dx0, dy0 + dh - 1, dx1, "\xe2\x94\x94" + dbar + "\xe2\x94\x98", ls);
    int yy = dy0 + 1;
    for (auto& l : info) { if (yy < h - 2) put(dx0 + 2, yy, dx1 - 2, !l.empty() && l[0] == '!' ? l.substr(1) : l, !l.empty() && l[0] == '!' ? er : bs); yy++; }
    int by = dy0 + 2 + (int)info.size(), bx = dx0 + 2;
    kgeo[4] = by, kbx.clear();
    for (int i = 0; i < 4 && by < h - 2; i++) {
        int from = bx;
        Style on = cap;
        bx = put(bx, by, dx1 - 1, std::string("[ ") + BTN[i] + " ]", i == kbtn ? on : bs);
        kbx.push_back({from, bx - 1});
        bx++;
    }
}

void Tui::keys_key(const std::string& k) {
    auto act = [&](int btn) {  // 0 Replace, 1 Add, 2 Default, 3 Cancel
        if (btn == 3) { kact.clear(), kmsg.clear(); return; }
        if (btn != 2 && kgot.empty()) { kmsg = "Press a key first"; return; }
        std::string cmd = btn == 2 ? "/keys default " + kact : std::string(btn == 1 ? "/keys add " : "/keys set ") + kact + " " + kgot[0] + (kgot.size() > 1 ? ">" + kgot[1] : "");
        kact.clear();
        Buffer* h = c.home;
        long long from = h->added;
        c.exec(h, cmd);
        kmsg = h->added > from ? clean(h->lines.back().text) : "";  // "saved", or why not
    };
    bool enter = k == "\r" || k == "\n", esc = k == "\x1b", back = k == "\x7f" || k == "\b";
    if (!kact.empty()) {  // learning: every key is the answer, but these four
        kmsg.clear();
        if (esc) act(3);
        else if (enter) act(kbtn);
        else if (k == "\t") kbtn = (kbtn + 1) % 4;
        else if (back) kgot.clear();
        else {
            std::string sp = learn_spec(k);
            if (kgot.size() == 1 && sp == kgot[0]) return;  // the first twice types what it did before: not a combo
            std::string why = kgot.size() == 1 ? key_problem(kgot[0] + ">" + sp) : key_problem(sp);
            if (sp.empty()) why = "that key can't be bound";
            if (kgot.size() != 1) kgot.clear();
            if (!why.empty()) kmsg = why;
            else kgot.push_back(sp), kbtn = 0;
        }
        return;
    }
    kmsg.clear();
    int n = (int)kr.size(), last = std::max(0, n - kgeo[3]), d = 0, steps = 1;
    bool up = k == "\x1b[A" || k == "\x1bOA", down = k == "\x1b[B" || k == "\x1bOB";
    if (down) d = 1;
    else if (up) d = -1;
    else if (k == "\x1b[6~" || k == " ") d = 1, steps = kgeo[3];
    else if (k == "\x1b[5~") d = -1, steps = kgeo[3];
    else if (k == "\x1b[H" || k == "\x1b[1~") d = -1, steps = n;
    else if (k == "\x1b[F" || k == "\x1b[4~") d = 1, steps = n;
    if (d) {  // to the next row that can change; past the last one the list still scrolls to its end
        int at = ksel;
        for (int i = at + d; i >= 0 && i < n && steps > 0; i += d)
            if (!kr[i].act.empty()) ksel = i, steps--;
        if (ksel == at) ktop = d > 0 ? last : 0;
        else if (ksel < ktop + 1) ktop = std::max(0, ksel - 1);
        else if (ksel >= ktop + kgeo[3]) ktop = std::min(last, ksel - kgeo[3] + 1);
    } else if (enter && ksel >= 0 && ksel < n && !kr[ksel].act.empty()) kact = kr[ksel].act, kdesc = kr[ksel].desc, kgot.clear(), kbtn = 0;
    else dlg = 0;  // Esc, q, Ctrl+C: anything else closes
}

// the wheel scrolls, a click picks a row (or a button of the learning box), a click outside closes
void Tui::keys_mouse(int bt, int x, int y) {
    if (!kgeo[5]) return;
    if (!kact.empty()) {
        for (int i = 0; bt == 0 && y == kgeo[4] && i < (int)kbx.size(); i++)
            if (x >= kbx[i][0] && x <= kbx[i][1]) {
                kmsg.clear(), kbtn = i;
                return keys_key("\r");  // as Enter on that button
            }
        return;
    }
    int n = (int)kr.size();
    if (bt == 64 || bt == 65) { ktop = std::max(0, std::min(n - kgeo[3], ktop + (bt == 64 ? -1 : 1))); return; }
    if (bt != 0) return;
    if (x < kgeo[0] || x >= kgeo[0] + kgeo[1] || y < kgeo[2] - 1 || y > kgeo[2] + kgeo[3] + 1) { dlg = 0; return; }
    int i = ktop + y - kgeo[2];
    if (y >= kgeo[2] && y < kgeo[2] + kgeo[3] && i < n && !kr[i].act.empty()) ksel = i, kmsg.clear(), keys_key("\r");
}

// ---- /theme alone: the theme picker, as iSekur's --------------------------------------------------------------------
//   ┌─ Theme ────────────────────────────────┐
//   │ filter: mi                             │
//   │ Installed                              │
//   │ ▸ mirc                                 │
//   │ ↑↓ preview · Enter keep · Esc back     │
//   └────────────────────────────────────────┘
// ponytail: the catalog's themes aren't previewed (that is a download per arrow key); Enter installs one, which shows it
void Tui::open_themes() {
    dlg = 7, tq.clear(), tdel.clear(), ttop = 0, tgeo[4] = 0, torig = c.theme.name;
    c.theme_catalog([](bool) {});
    theme_find(torig);
}

Tui::~Tui() {
    std::lock_guard<std::recursive_mutex> l(c.mu);
    if (dlg == 7) theme_show(torig);  // gone with the picker open: the theme it had
    c.screens--, alive.reset();
}

std::vector<Tui::ThemeRow> Tui::theme_list(const ThemeCat& cat) const {
    std::string q = irc_lower(tq);
    std::vector<ThemeRow> out;
    auto group = [&](const char* head, char kind, const std::vector<std::string>& names, const char* none) {
        out.push_back({'h', head});
        size_t n = out.size();
        for (auto& x : names) if (irc_lower(x).find(q) != std::string::npos) out.push_back({kind, x});
        if (out.size() == n) out.push_back({'n', none});
    };
    group("Installed", 'i', theme_names(), "no theme matches");
    group("Available", 'a', cat.avail, cat.st == 2 ? "the catalog can't be reached" : cat.st == 0 ? "loading the catalog…" : q.empty() ? "you have every theme in the catalog" : "no theme matches");
    return out;
}

// the pickable row at `at`, else the next that way, else the other; -1: none
static int theme_row(const std::vector<char>& kinds, int at, int step) {
    int n = (int)kinds.size();
    at = std::max(0, std::min(at, n - 1));
    for (int d : {step, -step})
        for (int i = at; i >= 0 && i < n; i += d)
            if (kinds[i] == 'i' || kinds[i] == 'a') return i;
    return -1;
}
template <class V> static std::vector<char> kinds_of(const V& l) { std::vector<char> k; for (auto& r : l) k.push_back(r.kind); return k; }

void Tui::theme_show(const std::string& name) {
    if (name == c.theme.name || !load_theme(name, c.theme)) return;
    c.ver++;
    if (c.cast) c.cast(c.web_theme());
}

void Tui::theme_find(const std::string& name) {
    auto l = theme_list(c.theme_cat());
    for (size_t i = 0; i < l.size(); i++)
        if ((l[i].kind == 'i' || l[i].kind == 'a') && l[i].name == name) { tsel = (int)i; return; }
    tsel = std::max(0, theme_row(kinds_of(l), 0, 1));
}

void Tui::theme_move(int at, int step) {
    auto l = theme_list(c.theme_cat());
    if (int i = theme_row(kinds_of(l), at, step); i >= 0) {
        tsel = i;
        if (l[i].kind == 'i') theme_show(l[i].name);  // the live preview
    }
}

void Tui::theme_key(const std::string& k) {
    ThemeCat cat = c.theme_cat();
    auto l = theme_list(cat);
    int n = (int)l.size(), cur = theme_row(kinds_of(l), tsel, 1);
    auto has = [](const std::vector<std::string>& v, const std::string& x) { return std::find(v.begin(), v.end(), x) != v.end(); };
    if (!tdel.empty()) {  // uninstall? y does, anything else doesn't
        std::string name;
        name.swap(tdel);
        if (k != "y" && k != "Y") return;
        theme_show(torig);  // so /theme remove goes back to default only when it takes the one in use
        if (torig == name) torig = "default";
        c.exec(c.active, "/theme remove " + name);
        theme_find(c.theme.name);
        return;
    }
    if (k == "\x1b" || k == "\x03") {  // the filter first, then back to the theme it had
        if (k == "\x1b" && !tq.empty()) { tq.clear(); theme_find(c.theme.name); return; }
        theme_show(torig), dlg = 0;
        return;
    }
    if (k == "\r" || k == "\n") {
        dlg = 0;
        if (cur >= 0 && l[cur].kind == 'a') { theme_show(torig); c.exec(c.active, "/theme install " + l[cur].name); return; }
        if (cur >= 0) theme_show(l[cur].name);  // nothing matches: the one on screen
        if (c.theme.name != torig) c.exec(c.active, "/set theme " + c.theme.name);
        return;
    }
    bool own = cur >= 0 && l[cur].kind == 'i' && has(cat.own, l[cur].name);
    if (k == "\x1b[15~") {  // F5
        if (cur >= 0 && has(cat.upd, l[cur].name)) c.exec(c.active, "/theme update " + l[cur].name);
        return;
    }
    if (k == "\x1b[3~" || k == "\x1bu" || k == "\x1bU") {  // Del, Alt+U
        if (own) tdel = l[cur].name;
        return;
    }
    int rows = std::max(1, tgeo[3]);
    if (k == "\x1b[A" || k == "\x1bOA") theme_move(std::max(cur, 0) - 1, -1);
    else if (k == "\x1b[B" || k == "\x1bOB") theme_move(std::max(cur, 0) + 1, 1);
    else if (k == "\x1b[5~") theme_move(cur - rows, -1);
    else if (k == "\x1b[6~") theme_move(cur + rows, 1);
    else if (k == "\x1b[H" || k == "\x1bOH" || k == "\x1b[1~") theme_move(0, 1);
    else if (k == "\x1b[F" || k == "\x1bOF" || k == "\x1b[4~") theme_move(n - 1, -1);
    else if (k == "\x7f" || k == "\b") {
        if (tq.empty()) return;
        while (!tq.empty() && ((unsigned char)tq.back() & 0xc0) == 0x80) tq.pop_back();
        if (!tq.empty()) tq.pop_back();
        ttop = 0, theme_move(0, 1);
    } else if ((unsigned char)k[0] >= 0x20 && k[0] != 0x7f && tq.size() < 40) tq += k, ttop = 0, theme_move(0, 1);
}

// the wheel moves, a click picks (twice: Enter)
void Tui::theme_mouse(int bt, int x, int y) {
    if (!tgeo[4] || !tdel.empty()) return;
    if (bt == 64 || bt == 65) return theme_key(bt == 64 ? "\x1b[A" : "\x1b[B");
    int i = y - tgeo[2], j = ttop + i;
    if (bt != 0 || i < 0 || i >= tgeo[3] || x <= tgeo[0] || x >= tgeo[0] + tgeo[1] - 1) return;
    auto l = theme_list(c.theme_cat());
    if (j >= (int)l.size() || (l[j].kind != 'i' && l[j].kind != 'a')) return;
    long long now = c.now_ms ? c.now_ms() : 0;
    bool again = tsel == j && now - tclick < 500;
    tclick = now;
    theme_move(j, 1);
    if (again) theme_key("\r");
}

void Tui::draw_themes(int& cx, int& cy) {
    const Theme& T = c.theme;
    Style def = T.get("default"), bs = over(T.get("menu", "nicklist"), def), ls = over(T.get("menu_border", "separator"), bs), hs = bs, dim = over(T.get("timestamp", "menu"), bs),
          sl = over(T.get("menu_sel", "tab_active"), bs), in = over(T.get("input"), def);
    for (Style* st : {&ls, &dim}) st->bg = bs.bg;
    hs.attr |= A_BOLD;
    tgeo[4] = 0;
    if (w < 30 || h < 10) { put(0, h - 2, w, "The terminal is too small for the theme picker (Esc closes it)", over(T.get("error"), def)); return; }
    ThemeCat cat = c.theme_cat();
    auto l = theme_list(cat);
    auto kinds = kinds_of(l);
    int n = (int)l.size(), rows = std::max(1, std::min({n, h - 9, 14})), bw = std::min(w - 2, 56), x0 = (w - bw) / 2, x1 = x0 + bw, bh = rows + 7;
    int y0 = std::max(0, (h - bh) / 2 - 1), ly = y0 + 2;
    int cur = theme_row(kinds, tsel, 1);  // the list changed under it (the catalog came, a theme went)
    tsel = std::max(0, cur);
    if (tsel <= ttop) ttop = std::max(0, tsel - 1);  // its heading stays in sight
    if (tsel >= ttop + rows) ttop = tsel - rows + 1;
    if (theme_row(kinds, tsel + 1, 1) <= tsel) ttop = n - rows;  // on the last theme: the notes under it show too
    ttop = std::max(0, std::min(ttop, n - rows));
    tgeo[0] = x0, tgeo[1] = bw, tgeo[2] = ly, tgeo[3] = rows, tgeo[4] = 1;
    for (int y = y0; y < y0 + bh && y < h; y++) {
        if (x0 > 0 && !g[y * w + x0].ch) g[y * w + x0 - 1] = {' ', def};  // never half a wide character beside it
        if (x1 < w && !g[y * w + x1].ch) g[y * w + x1] = {' ', def};
        fill(x0, y, x1, bs);
        put(x0, y, x1, "│", ls), put(x1 - 1, y, x1, "│", ls);
    }
    std::string bar;
    for (int i = 0; i < bw - 2; i++) bar += "─";
    put(x0, y0, x1, "┌" + bar + "┐", ls), put(x0, y0 + bh - 1, x1, "└" + bar + "┘", ls);
    put(x0 + 2, y0, x1 - 2, " Theme ", hs);
    int fx = put(x0 + 2, y0 + 1, x1 - 2, "filter: ", hs);
    fill(fx, y0 + 1, x1 - 2, in);
    cx = std::min(put(fx, y0 + 1, x1 - 2, tq, in), x1 - 2), cy = y0 + 1;
    auto has = [](const std::vector<std::string>& v, const std::string& x) { return std::find(v.begin(), v.end(), x) != v.end(); };
    for (int i = 0; i < rows && ttop + i < n; i++) {
        const ThemeRow& r = l[ttop + i];
        int y = ly + i;
        if (r.kind == 'h') { put(x0 + 2, y, x1 - 2, r.name, hs); continue; }
        if (r.kind == 'n') { put(x0 + 4, y, x1 - 2, r.name, dim); continue; }
        bool on = ttop + i == cur;
        Style st = on ? sl : bs;
        fill(x0 + 1, y, x1 - 1, st);
        int nx = put(x0 + 2, y, x1 - 2, (on ? "▸ " : "  ") + r.name, st);
        if (r.kind == 'i' && has(cat.own, r.name)) nx = put(nx + 1, y, x1 - 2, "◆", st);  // from the catalog: it can go
        if (r.kind == 'i' && has(cat.upd, r.name)) nx = put(nx + 1, y, x1 - 2, "↑ update", st);
        if (r.name == torig) { Style d = dim; d.bg = st.bg; put(nx + 1, y, x1 - 2, "(was)", d); }
    }
    std::string hint = "↑↓ preview · type: filter · Enter keep · Esc back";
    if (cur >= 0) {  // three lines about it: the description, who made it, where and when
        const std::string& name = l[cur].name;
        bool own = l[cur].kind == 'i' && has(cat.own, name);
        bool newer = l[cur].kind == 'a' && has(cat.newer, name);
        if (l[cur].kind == 'a') hint = newer ? "↑↓ preview · Esc back" : "Enter install · Esc back";
        else if (own) hint = std::string(has(cat.upd, name) ? "F5 update · " : "") + "Enter keep · Del uninstall · Esc back";
        std::map<std::string, std::string> info;
        if ((l[cur].kind == 'a' || own) && cat.info.count(name)) info = cat.info[name];
        auto join = [](std::string a, const std::string& b) { return a.empty() ? b : b.empty() ? a : a + " · " + b; };
        std::string about = info["description"], by = join(info["author"].empty() ? "" : "by " + info["author"], info["contact"]),
                    at = join(info["github"].empty() ? "" : "@" + info["github"], info["added"].empty() ? "" : "added " + info["added"]);
        if (info.empty() && l[cur].kind == 'i') about = own ? "From the catalog" : "Comes with the firmware";
        if (newer) about = "Needs a newer iSekur: update it, then install";
        int y = y0 + bh - 5;
        for (auto& s : {about, by, at}) put(x0 + 2, y, x1 - 2, s, y == y0 + bh - 5 ? bs : dim), y++;
    }
    if (!tdel.empty()) hint = "Delete " + tdel + "? y: yes · n or Esc: no";
    put(x0 + 2, y0 + bh - 2, x1 - 2, hint, tdel.empty() ? dim : hs);
}

// ---- /logs: the log browser ---------------------------------------------------------------------------------------
//   ┌─ Logs ──────────────────────────────────────────────────┐
//   │ Find / to type: words, "nick:alice"      e events shown │
//   ├────────────────────────┬────────────────────────────────┤
//   │ ▾ libera           212 │ 12:01:05 <alice> hello         │
//   │   ▾ #linux    3 days   │                                │
//   │       2026-12-16       │                                │
//   └────────────────────────┴────────────────────────────────┘
void Tui::logs_tree() {  // the nodes shown: networks, their chats if unfolded, a chat's days (newest first) if unfolded
    lnodes.clear();
    std::vector<size_t> idx(lfiles.size());
    for (size_t i = 0; i < idx.size(); i++) idx[i] = i;
    std::stable_sort(idx.begin(), idx.end(), [&](size_t a, size_t z) {
        auto &x = lfiles[a], &y = lfiles[z];
        return x.net != y.net ? x.net < y.net : x.name != y.name ? x.name < y.name : x.day > y.day;
    });
    for (size_t p = 0; p < idx.size();) {
        const std::string net = lfiles[idx[p]].net;
        size_t q = p;
        while (q < idx.size() && lfiles[idx[q]].net == net) q++;
        lnodes.push_back({0, net, "", "", (int)(q - p), 0});
        for (size_t r = p; r < q && lopen.count(net);) {
            const std::string name = lfiles[idx[r]].name;
            size_t e = r;
            while (e < q && lfiles[idx[e]].name == name) e++;
            lnodes.push_back({1, net, name, "", (int)(e - r), 0});
            for (size_t d = r; d < e && lopen.count(net + "\t" + name); d++) lnodes.push_back({2, net, name, lfiles[idx[d]].day, 1, idx[d]});
            r = e;
        }
        p = q;
    }
    lsel = std::max(0, std::min(lsel, (int)lnodes.size() - 1));
}

void Tui::open_logs() {
    dlg = 5, lfocus = 0, lq.clear(), lsearch = false, lttop = 0, ltop = 0, lnote.clear(), ltext.clear(), lwrap.clear(), lwid = 0, lsel = 0, lcal = false, lask.clear(), lmsg.clear();
    lfiles = c.log_files();
    lopen.clear();
    auto [net, name] = c.log_of(c.active);  // this tab's chat, unfolded
    if (!net.empty()) lopen.insert(net), lopen.insert(net + "\t" + name);
    logs_tree();
    for (size_t i = 0; i < lnodes.size(); i++) if (lnodes[i].net == net && lnodes[i].lvl == 2) { lsel = (int)i; break; }
    logs_load();
}

void Tui::logs_load() {  // what the right side shows: the day's text, or the search's hits under the chosen network or chat
    ltext.clear(), lwrap.clear(), lwid = 0, lnote.clear();
    if (lnodes.empty()) return;
    const LNode& n = lnodes[lsel];
    if (lsearch && !lq.empty()) {
        bool more = false;
        auto hits = c.log_find(n.net, n.name, lq, levents, &more);
        for (auto& h : hits) ltext.push_back(h.name + " " + h.day + " " + Core::log_show(h.line));
        lnote = std::to_string(hits.size()) + (more ? "+" : "") + (hits.size() == 1 ? " hit" : " hits") + " in " + n.net + (n.name.empty() ? "" : " " + n.name);
        if (hits.empty()) ltext = {n.name.empty() ? "Nothing found" : "Nothing found. Every day of " + n.name + " was searched: for the whole network, pick it in the tree, then / and Enter"};
        ltop = 0;
        return;
    }
    if (n.lvl == 2) {
        bool cut = false;
        for (auto& l : log_read(lfiles[n.file].path, &cut)) {
            if (!levents && log_event(l)) continue;
            ltext.push_back(Core::log_show(l));
        }
        if (ltext.empty()) ltext = {"Nothing but joins, parts and the like on this day: e shows them"};
        if (cut) lnote = "only the last 256 KB of the day";
        ltop = 1 << 30;  // the end: clamped when drawn
    } else {
        ltext = {n.lvl == 0 ? std::to_string(n.n) + " files in " + n.net : std::to_string(n.n) + " days of " + n.name, "", "Enter unfolds it, / searches every day of it, Esc closes."};
        ltop = 0;
    }
}

static int cal_days(int y, int m) { static const int d[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31}; return m == 2 && (y % 4 == 0 && (y % 100 || y % 400 == 0)) ? 29 : d[m - 1]; }

void Tui::draw_logs(int& cx, int& cy) {
    const Theme& T = c.theme;
    Style def = T.get("default"), bs = over(T.get("menu", "nicklist"), def), ls = over(T.get("menu_border", "separator"), bs), hs = bs, dim = over(T.get("timestamp", "menu"), bs),
          sel = over(T.get("menu_sel", "tab_active"), bs), fs = over(T.get("input"), bs), keyst = over(T.get("set_key", "info"), bs);
    for (Style* st : {&ls, &dim, &keyst}) st->bg = bs.bg;
    hs.attr |= A_BOLD, keyst.attr |= A_BOLD;
    g.assign((size_t)w * h, {' ', def});
    if (w < 50 || h < 14) { put(0, 0, w, "terminal too small for /logs", def); return; }
    int bw = std::min(w - 2, 170), x0 = (w - bw) / 2, x1 = x0 + bw, tw = std::min(30, std::max(18, bw / 3)), xd = x0 + 1 + tw, by = 3;  // 18: a whole date
    std::vector<std::string> hints;  // the keys, on as many rows as they need
    for (auto& k : split(lfocus == 2 ? "type the words, nick:alice only theirs|Enter: search every day|Esc: back" : "\xe2\x86\x91\xe2\x86\x93 move|Enter: open|Tab: text|/: find|e: events|c: calendar|d: delete (D: all)|q: close", '|')) {
        if (hints.empty() || ucols(hints.back() + " \xc2\xb7 " + k) > bw - 4) hints.push_back(k);
        else hints.back() += " \xc2\xb7 " + k;
    }
    int sep2 = h - 2 - (int)hints.size(), rows = sep2 - by;
    lgeo[0] = x0, lgeo[1] = tw, lgeo[2] = by, lgeo[3] = rows, lgeo[4] = xd + 1, lgeo[5] = 1;
    for (int y = 0; y < h; y++) fill(x0, y, x1, bs), put(x0, y, x1, "\xe2\x94\x82", ls), put(x1 - 1, y, x1, "\xe2\x94\x82", ls);
    std::string bar;
    for (int i = 0; i < bw - 2; i++) bar += "\xe2\x94\x80";
    put(x0, 0, x1, "\xe2\x94\x8c" + bar + "\xe2\x94\x90", ls), put(x0, h - 1, x1, "\xe2\x94\x94" + bar + "\xe2\x94\x98", ls);
    put(x0, 2, x1, "\xe2\x94\x9c" + bar + "\xe2\x94\xa4", ls), put(x0, sep2, x1, "\xe2\x94\x9c" + bar + "\xe2\x94\xa4", ls);
    for (int y = by; y < sep2; y++) put(xd, y, xd + 1, "\xe2\x94\x82", ls);
    put(xd, 2, xd + 1, "\xe2\x94\xac", ls), put(xd, sep2, xd + 1, "\xe2\x94\xb4", ls);
    put(x0 + 2, 0, x1 - 1, " Logs ", hs);
    int fx = put(x0 + 2, 1, x1 - 2, "Find ", hs), fw = std::min(44, bw - 38);  // 38: what's around it
    fill(fx, 1, fx + fw, fs);
    if (lq.empty() && lfocus != 2) put(fx + 1, 1, fx + fw, "/ to type: words, nick:alice", dim);
    else put(fx + 1, 1, fx + fw - 1, lq, fs);
    if (lfocus == 2) cx = std::min(fx + 1 + ucols(lq), fx + fw - 1), cy = 1;
    int sx = put(fx + fw + 2, 1, x1 - 2, "e", keyst);
    put(sx, 1, x1 - 2, levents ? " events shown" : " events hidden", dim);
    long long used = 0;
    for (auto& f : lfiles) used += f.size;
    char tot[64];
    snprintf(tot, sizeof tot, " %lld KB on disk \xc2\xb7 %zu %s ", (used + 1023) / 1024, lfiles.size(), lfiles.size() == 1 ? "file" : "files");
    int tx = x1 - 2 - ucols(tot);
    if (tx > xd + 1) put(tx, 2, x1 - 2, tot, hs);
    // the tree
    if (lnodes.empty()) {
        put(x0 + 2, by, xd, "No logs yet", hs);
        if (!c.on("general", "log")) put(x0 + 2, by + 2, xd, "Logging is off:", dim), put(x0 + 2, by + 3, xd, "/log on", keyst);
    }
    if (lsel < lttop) lttop = lsel;
    if (lsel >= lttop + rows) lttop = lsel - rows + 1;
    for (int i = 0; i < rows && lttop + i < (int)lnodes.size(); i++) {
        const LNode& n = lnodes[lttop + i];
        int y = by + i;
        bool on = lttop + i == lsel, focus = on && lfocus == 0;
        Style st = focus ? sel : bs, d = dim;
        if (focus) d = sel;
        else if (on) st.attr |= A_BOLD | A_UNDER;
        fill(x0 + 1, y, xd, st);
        std::string label, right;
        if (n.lvl == 0) label = std::string(lopen.count(n.net) ? "\xe2\x96\xbe " : "\xe2\x96\xb8 ") + n.net, right = std::to_string(n.n);
        else if (n.lvl == 1) label = std::string(lopen.count(n.net + "\t" + n.name) ? "  \xe2\x96\xbe " : "  \xe2\x96\xb8 ") + n.name, right = std::to_string(n.n) + (n.n == 1 ? " day" : " days");
        else label = "      " + n.day, right = lfiles[n.file].size < 1024 ? std::to_string(lfiles[n.file].size) + " B" : std::to_string(lfiles[n.file].size / 1024) + " KB";
        if (n.lvl == 2 && x0 + 2 + ucols(label) + 1 > xd - 1 - ucols(right)) right.clear();  // narrow: the whole date, not the size
        int rx = std::max(x0 + 2, xd - 1 - ucols(right));
        put(x0 + 2, y, right.empty() ? xd : rx - 1, label, st);
        put(rx, y, xd, right, d);
    }
    // the text, wrapped to its width; the end of it first
    int vx = xd + 2, vw = x1 - 2 - vx, vrows = rows - (lnote.empty() ? 0 : 1);
    if (lwid != vw) {
        lwrap.clear(), lwid = vw;
        for (auto& line : ltext) {
            std::string cur;
            int cw = 0;
            for (size_t i = 0; i < line.size();) {
                size_t at = i;
                int wd = cp_width(utf8_next(line, i));
                if (cw + wd > vw && !cur.empty()) {  // at a space, if there is one in the second half
                    size_t sp = cur.rfind(' ');
                    sp = sp == std::string::npos || sp < cur.size() / 2 ? cur.size() : sp + 1;
                    lwrap.push_back(cur.substr(0, sp)), cur.erase(0, sp), cw = ucols(cur);
                }
                cur += line.substr(at, i - at), cw += wd;
            }
            lwrap.push_back(cur);
        }
    }
    int last = std::max(0, (int)lwrap.size() - vrows);
    ltop = std::max(0, std::min(ltop, last));
    for (int i = 0; i < vrows && ltop + i < (int)lwrap.size(); i++) put(vx, by + i, x1 - 2, lwrap[ltop + i], bs);
    if (!lnote.empty()) put(vx, by + rows - 1, x1 - 2, lnote, dim);
    if (ltop < last) put(x1 - 3, by + vrows - 1, x1 - 2, "\xe2\x86\x93", dim);
    if (lcal) {  // the calendar of the chat picked, over the text
        std::set<int> have;
        for (auto& f : lfiles)
            if (f.net == lcnet && f.name == lcname && atoi(f.day.substr(0, 4).c_str()) == lcy && atoi(f.day.substr(5, 2).c_str()) == lcm) have.insert(atoi(f.day.substr(8, 2).c_str()));
        int cw = 30, ch = 13, cx0 = xd + 1 + std::max(0, (x1 - 1 - xd - cw) / 2), cy0 = by + std::max(0, (rows - ch) / 2);
        for (int y = cy0; y < cy0 + ch; y++) fill(cx0, y, cx0 + cw, bs), put(cx0, y, cx0 + 1, "\xe2\x94\x82", ls), put(cx0 + cw - 1, y, cx0 + cw, "\xe2\x94\x82", ls);
        std::string bar2;
        for (int i = 0; i < cw - 2; i++) bar2 += "\xe2\x94\x80";
        put(cx0, cy0, cx0 + cw, "\xe2\x94\x8c" + bar2 + "\xe2\x94\x90", ls), put(cx0, cy0 + ch - 1, cx0 + cw, "\xe2\x94\x94" + bar2 + "\xe2\x94\x98", ls);
        put(cx0 + 2, cy0, cx0 + cw - 1, " Calendar \xc2\xb7 " + lcname.substr(0, 14) + " ", hs);
        static const char* const MON[] = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};
        std::string mt = std::string(MON[lcm - 1]) + " " + std::to_string(lcy);
        put(cx0 + 2, cy0 + 2, cx0 + cw, "\xe2\x97\x82", keyst), put(cx0 + cw - 3, cy0 + 2, cx0 + cw, "\xe2\x96\xb8", keyst);
        put(cx0 + (cw - (int)mt.size()) / 2, cy0 + 2, cx0 + cw - 3, mt, hs);
        const char* wd[] = {"Mo", "Tu", "We", "Th", "Fr", "Sa", "Su"};
        for (int i = 0; i < 7; i++) put(cx0 + 4 + i * 3, cy0 + 3, cx0 + cw, wd[i], dim);
        tm t1{};
        t1.tm_year = lcy - 1900, t1.tm_mon = lcm - 1, t1.tm_mday = 1, t1.tm_hour = 12, t1.tm_isdst = -1;
        mktime(&t1);
        int off = (t1.tm_wday + 6) % 7, nd = cal_days(lcy, lcm);
        for (int d = 1; d <= nd; d++) {
            int k = off + d - 1, x = cx0 + 4 + (k % 7) * 3, y = cy0 + 4 + k / 7;
            Style st = d == lcd ? sel : have.count(d) ? keyst : dim;
            char nb[16];
            snprintf(nb, sizeof nb, "%2d", d);
            if (d == lcd) put(x - 1, y, x, " ", st), put(x + 2, y, x + 3, " ", st);
            put(x, y, x + 2, nb, st);
        }
        std::string cnt = std::to_string(have.size()) + (have.size() == 1 ? " day" : " days") + " with a log";
        put(cx0 + 2, cy0 + ch - 2, cx0 + cw - 1, cnt, dim);
    }
    if (!lask.empty() || !lmsg.empty()) put(x0 + 2, h - 2, x1 - 2, lask.empty() ? lmsg : lask + "  y: yes \xc2\xb7 n: no", lask.empty() ? keyst : hs);
    else for (size_t i = 0; i < hints.size(); i++) put(x0 + 2, sep2 + 1 + (int)i, x1 - 2, hints[i], dim);
}

void Tui::logs_cal() {  // the calendar of the chat picked, at the day shown or its newest
    const LNode& n = lnodes[lsel];
    if (n.lvl == 0) { lmsg = "Pick a chat first: the calendar shows its days"; return; }
    std::string day = n.lvl == 2 ? n.day : "";
    for (auto& f : lfiles) if (day.empty() && f.net == n.net && f.name == n.name) day = f.day;  // newest first
    if (day.size() < 10) return;
    lcnet = n.net, lcname = n.name, lcy = atoi(day.c_str()), lcm = atoi(day.c_str() + 5), lcd = atoi(day.c_str() + 8), lcal = true;
}

void Tui::logs_delete() {
    int n = c.log_remove(ldel.lvl < 0 ? "" : ldel.net, ldel.lvl < 1 ? "" : ldel.name, ldel.lvl == 2 ? ldel.day : "");
    lfiles = c.log_files(), logs_tree(), lsel = std::min(lsel, std::max(0, (int)lnodes.size() - 1)), logs_load();
    lmsg = n ? "Deleted " + std::to_string(n) + (n == 1 ? " log file" : " log files") : "Nothing was deleted";
}

void Tui::logs_key(const std::string& k) {
    lmsg.clear();
    if (!lask.empty()) {  // delete them? y, then the lock password when locking is on
        lask.clear();
        if (k != "y" && k != "Y") return;
        if (!c.lock_on()) return logs_delete();
        dlg = 0;
        c.ask(c.active, "lock password", [this, w = std::weak_ptr<bool>(alive)](const std::string& p) {
            if (p.empty() || w.expired()) return;  // expired: this console left before the answer
            c.lock_try(p, "nothing was deleted", [this, w](const std::string& e) {
                if (w.expired()) return;
                if (!e.empty()) return c.print(c.active, LK::ERROR, e);
                logs_delete(), open_logs(), lmsg = "Deleted", c.ver++;
            });
        }, true, "Delete logs", {"Locking is on: the lock password deletes logs"});
        return;
    }
    if (lcal) {  // the calendar: arrows move the day, PgUp PgDn the month, Enter opens it
        auto move = [&](int dd) {
            tm t1{};
            t1.tm_year = lcy - 1900, t1.tm_mon = lcm - 1, t1.tm_mday = lcd + dd, t1.tm_hour = 12, t1.tm_isdst = -1;
            mktime(&t1), lcy = t1.tm_year + 1900, lcm = t1.tm_mon + 1, lcd = t1.tm_mday;
        };
        auto month = [&](int dm) { lcm += dm; if (lcm < 1) lcm = 12, lcy--; if (lcm > 12) lcm = 1, lcy++; lcd = std::min(lcd, cal_days(lcy, lcm)); };
        if (k == "\x1b[D" || k == "\x1bOD") move(-1);
        else if (k == "\x1b[C" || k == "\x1bOC") move(1);
        else if (k == "\x1b[A" || k == "\x1bOA") move(-7);
        else if (k == "\x1b[B" || k == "\x1bOB") move(7);
        else if (k == "\x1b[5~") month(-1);
        else if (k == "\x1b[6~") month(1);
        else if (k == "\r" || k == "\n") {
            char day[16];
            snprintf(day, sizeof day, "%04d-%02d-%02d", lcy, lcm, lcd);
            lopen.insert(lcnet), lopen.insert(lcnet + "\t" + lcname), logs_tree();
            for (size_t i = 0; i < lnodes.size(); i++)
                if (lnodes[i].lvl == 2 && lnodes[i].net == lcnet && lnodes[i].name == lcname && lnodes[i].day == day) { lcal = false, lsel = (int)i, lsearch = false, lq.clear(), logs_load(); return; }
            lmsg = std::string("No log for ") + day;
        } else if (k == "c" || k == "q" || k == "\x1b" || k == "\x03") lcal = false;
        return;
    }
    if ((k == "d" || k == "D") && lfocus != 2 && !lnodes.empty()) {
        const LNode& n = lnodes[lsel];
        ldel = k == "D" ? LNode{-1, "", "", "", 0, 0} : n;
        int files = 0;
        for (auto& f : lfiles) files += (ldel.lvl < 0 || f.net == ldel.net) && (ldel.lvl < 1 || f.name == ldel.name) && (ldel.lvl < 2 || f.day == ldel.day);
        lask = "Delete " + std::to_string(files) + (files == 1 ? " log file" : " log files") + (ldel.lvl < 0 ? " (all of them)" : ldel.lvl == 0 ? " of " + ldel.net : ldel.lvl == 1 ? " of " + ldel.name : " of " + ldel.name + ", " + ldel.day) + "?";
        return;
    }
    if (k == "c" && lfocus != 2 && !lnodes.empty()) return logs_cal();
    bool up = k == "\x1b[A" || k == "\x1bOA", down = k == "\x1b[B" || k == "\x1bOB", left = k == "\x1b[D" || k == "\x1bOD", right = k == "\x1b[C" || k == "\x1bOC";
    bool enter = k == "\r" || k == "\n", back = k == "\x7f" || k == "\b", esc = k == "\x1b";
    int page = std::max(1, lgeo[3] - 1);
    if (lfocus == 2) {  // the find line
        if (enter) { lfocus = 0, lsearch = !lq.empty(), logs_load(); }
        else if (esc || k == "\x03") lfocus = 0;
        else if (back) { while (!lq.empty() && ((unsigned char)lq.back() & 0xc0) == 0x80) lq.pop_back(); if (!lq.empty()) lq.pop_back(); }
        else if (k == "\x15") lq.clear();
        else if (!k.empty() && (unsigned char)k[0] >= 0x20 && k[0] != 0x7f && k[0] != 0x1b && lq.size() < 120) lq += k;
        return;
    }
    if (k == "\x03" || k == "q" || esc) {
        if (esc && lsearch) lsearch = false, lq.clear(), logs_load();  // the search first, then the window
        else dlg = 0;
        return;
    }
    if (k == "/") { lfocus = 2; return; }
    if (k == "e") { levents = !levents, logs_load(); return; }
    if (k == "\t") { lfocus = lfocus ? 0 : 1; return; }
    if (k == "\x1b[5~") { ltop -= page; return; }
    if (k == "\x1b[6~" || k == " ") { if (lfocus == 1 || k != " ") { ltop += page; return; } }
    if (k == "\x1b[H" || k == "\x1b[1~") { if (lfocus == 1) { ltop = 0; return; } lsel = 0, logs_load(); return; }
    if (k == "\x1b[F" || k == "\x1b[4~") { if (lfocus == 1) { ltop = 1 << 30; return; } lsel = (int)lnodes.size() - 1, logs_load(); return; }
    if (lfocus == 1) {
        if (up) ltop--;
        else if (down) ltop++;
        else if (left) lfocus = 0;
        return;
    }
    if (lnodes.empty()) return;
    const LNode n = lnodes[lsel];
    std::string key = n.lvl == 0 ? n.net : n.net + "\t" + n.name;
    auto fold = [&](bool open) {
        if (n.lvl == 2) return;
        if (open) lopen.insert(key); else lopen.erase(key);
        logs_tree();
    };
    if (up && lsel) lsel--, logs_load();
    else if (down && lsel + 1 < (int)lnodes.size()) lsel++, logs_load();
    else if (right) { if (n.lvl < 2 && !lopen.count(key)) fold(true); else lfocus = 1; }
    else if (left) {
        if (n.lvl < 2 && lopen.count(key)) fold(false);
        else if (n.lvl > 0) {  // up to the parent
            while (lsel > 0 && lnodes[lsel].lvl >= n.lvl) lsel--;
            logs_load();
        }
    } else if (enter || k == " ") {
        if (n.lvl == 2) lfocus = 1;
        else fold(!lopen.count(key)), logs_load();
    }
}

void Tui::logs_mouse(int bt, int x, int y) {
    if (!lgeo[5]) return;
    bool in_tree = x < lgeo[0] + 1 + lgeo[1];
    if (bt == 64 || bt == 65) {
        if (in_tree) { if (bt == 64 ? lsel > 0 : lsel + 1 < (int)lnodes.size()) lsel += bt == 64 ? -1 : 1, logs_load(); }
        else ltop += bt == 64 ? -3 : 3;
        return;
    }
    if (bt != 0) return;
    if (y == 1) { lfocus = 2; return; }
    int i = y - lgeo[2];
    if (i < 0 || i >= lgeo[3]) return;
    if (!in_tree) { lfocus = 1; return; }
    if (lttop + i >= (int)lnodes.size()) return;
    bool again = lsel == lttop + i;
    lsel = lttop + i, lfocus = 0, logs_load();
    if (again) logs_key("\r");
}

// ---- Ctrl+C: the color palette over the input line, as iSekur's ----------------------------
//   ┌ Color ─────────────────────────────┐
//   │  Text  Background           Sample │   Tab or a click: which one the colors set
//   │  00  01  02  03 [04] 05  06  07    │   the 16 colors every client shows
//   │  08  09  10  11  12  13  14  15    │
//   │  B  U  I   text red · bg none      │   bold, underline, italic: on in reverse
//   │  ←→↑↓ Tab · C-b C-_ C-] · ⏎ · Esc  │
static const char* const PAL_NAMES[16] = {"white", "black", "navy", "green", "red", "maroon", "purple", "orange",
                                          "yellow", "lime", "teal", "cyan", "blue", "pink", "grey", "silver"};
static bool pal_digit(char c) { return c >= '0' && c <= '9'; }
// the grid: the 16 in two rows of 8 (4 cells each); "More colors" adds 16-87 in six rows of 12 (one hue a column, dark
// to light) and the greys 88-98 in one row (3 cells each). Up/Down go to the color under the same spot in the next row
static void pal_cell(int n, int& row, int& x) {
    if (n < 16) row = n / 8, x = (n % 8) * 4 + 2;
    else if (n < 88) row = 2 + (n - 16) / 12, x = (n - 16) % 12 * 3 + 1;
    else row = 8, x = (n - 88) * 3 + 1;
}
static int pal_step(int v, int k, bool more) {  // k: 0 left, 1 right, 2 up, 3 down
    int n = more ? 99 : 16, rows = more ? 9 : 2, row, x;
    if (v < 0 || v >= n) return 0;
    if (k == 0) return (v + n - 1) % n;
    if (k == 1) return (v + 1) % n;
    pal_cell(v, row, x);
    row = (row + (k == 3 ? 1 : -1) + rows) % rows;
    if (row < 2) return row * 8 + std::min(x / 4, 7);
    if (row < 8) return 16 + (row - 2) * 12 + std::min(x / 3, 11);
    return 88 + std::min(x / 3, 10);
}
static RGB pal_rgb(int n) {  // color n as the chat draws it
    RGB c = 0;
    char code[12];
    snprintf(code, sizeof code, "\x03" "01,%02dx", n);
    mirc_walk(code, Style{}, [&](uint32_t, const Style& st) { c = st.bg; });
    return c;
}
static bool pal_light(int n) {
    RGB c = pal_rgb(n);
    return ((c >> 16 & 255) * 299 + (c >> 8 & 255) * 587 + (c & 255) * 114) / 1000 > 140;
}
static int pal_ink(int bg) { return pal_light(bg) ? 1 : 0; }  // a background needs a color: black or white on it
static std::string pal_name(int v) { return v < 0 ? std::string("none") : v < 16 ? std::string(PAL_NAMES[v]) : std::to_string(v); }

size_t Tui::pal_code() const {
    if (!cur) return std::string::npos;
    size_t s = line.rfind('\x03', cur - 1);
    if (s == std::string::npos || cur - s > 6) return std::string::npos;
    size_t j = s + 1, d = 0;
    while (j < cur && d < 2 && pal_digit(line[j])) j++, d++;
    if (j < cur && line[j] == ',') {
        j++, d = 0;
        while (j < cur && d < 2 && pal_digit(line[j])) j++, d++;
    }
    return j == cur ? s : std::string::npos;
}

bool Tui::pal_on() {
    if (!pal.open) return false;
    size_t s = pal_code();
    if (s == std::string::npos) { pal.open = false; return false; }
    std::string d = line.substr(s + 1, cur - s - 1);
    if (d != pal.seen) {  // digits typed: the highlight follows them (99 and the other extended colors: none of the 16)
        pal.seen = d;
        size_t comma = d.find(',');
        auto num = [](const std::string& t) { return t.empty() ? -1 : atoi(t.c_str()) < 99 ? atoi(t.c_str()) : -1; };
        pal.fg = num(d.substr(0, comma));
        if (comma != std::string::npos) pal.bg = num(d.substr(comma + 1)), pal.on_bg = true;
        if (pal.fg >= 16 || pal.bg >= 16) pal_more = true;  // an extended one typed: shown
    }
    return true;
}

void Tui::pal_open() {
    if (line.size() >= 2000) return;
    pal = Pal{};
    line.insert(cur++, 1, '\x03');
    pal.open = true;
}

// Enter: the styles and the color into the code; nothing picked is Esc
void Tui::pal_put() {
    size_t s = pal_code();
    if (s == std::string::npos) return;
    pal.open = false;
    if (pal.fg < 0 && pal.bg < 0 && !pal.b && !pal.u && !pal.i) {  // a line that was only the code is empty again; a lone code typed into a line stays
        if (line == "\x03") line.clear(), cur = 0;
        return;
    }
    size_t j = cur;  // the code ends at the cursor: digits after it are the text's own
    std::string rep = std::string(pal.b ? "\x02" : "") + (pal.u ? "\x1f" : "") + (pal.i ? "\x1d" : "");
    if (pal.fg >= 0 || pal.bg >= 0) {
        char cc[12];
        int fg = pal.fg >= 0 ? pal.fg : pal_ink(pal.bg);
        snprintf(cc, sizeof cc, pal.bg >= 0 ? "\x03%02d,%02d" : "\x03%02d", fg, pal.bg);
        rep += cc;
    }
    size_t at = s + rep.size();
    if (pal.fg >= 0 && pal.bg < 0 && j + 1 < line.size() && line[j] == ',' && pal_digit(line[j + 1])) rep += "\x02\x02";  // ",5" after it isn't a background
    line.replace(s, j - s, rep);
    cur = at;
}

bool Tui::pal_key(uint32_t k) {
    int& v = pal.on_bg ? pal.bg : pal.fg;
    if (k == 0x1b || k == 3) {
        if (pal.on_bg && k == 0x1b) { pal.on_bg = false, pal.bg = -1; return true; }  // back to the text color
        pal.fg = pal.bg = -1, pal.b = pal.u = pal.i = false;
        pal_put();
        return true;
    }
    if (k >= PAL_LEFT && k <= PAL_DOWN) v = pal_step(v, (int)(k - PAL_LEFT), pal_more);
    else if (k == PAL_PGDN) pal_more = true;  // More colors
    else if (k == PAL_PGUP) { pal_more = false; if (pal.fg >= 16) pal.fg = -1; if (pal.bg >= 16) pal.bg = -1; }
    else if (k == 9) pal.on_bg = !pal.on_bg;
    else if (k == '\r' || k == '\n') pal_put();
    // the formatting keys turn bold, underline, italic on and off (plain b u i can't be: a word starting with one is text)
    else if (k == 2) pal.b = !pal.b;
    else if (k == 0x1f) pal.u = !pal.u;
    else if (k == 0x1d) pal.i = !pal.i;
    else {
        // typing the text right away: what was picked goes in first
        bool picked = pal.b || pal.u || pal.i || pal.fg >= 0 || pal.bg >= 0;
        if (picked && k >= 0x20 && k < PAL_LEFT && k != 0x7f && !(k < 0x80 && (pal_digit((char)k) || k == ','))) pal_put();
        return false;
    }
    return true;
}

void Tui::draw_pal(int y) {
    const Theme& T = c.theme;
    Style def = T.get("default"), bs = over(T.get("status"), def), hs = over(T.get("status_hi"), bs), ls = over(T.get("nicklist_border"), bs), dim = bs;
    ls.bg = bs.bg, dim.attr |= A_DIM, hs.attr |= A_BOLD;
    int pw = pal_more ? 42 : 38, ph = pal_more ? 15 : 8, x0 = 0, y0 = y - ph, x1 = x0 + pw;
    if (y0 < 0 || w < pw) { pal.x0 = -1; return; }
    pal.x0 = x0, pal.y0 = y0;
    for (int yy = y0; yy < y0 + ph; yy++) fill(x0, yy, x1, bs), put(x0, yy, x1, "│", ls), put(x1 - 1, yy, x1, "│", ls);
    for (int xx = x0; xx < x1; xx++) put(xx, y0, x1, "─", ls), put(xx, y0 + ph - 1, x1, "─", ls);
    put(x0, y0, x1, "┌", ls), put(x1 - 1, y0, x1, "┐", ls), put(x0, y0 + ph - 1, x1, "└", ls), put(x1 - 1, y0 + ph - 1, x1, "┘", ls);
    put(x0 + 2, y0, x1, " Color ", hs);
    Style mo = hs;
    mo.attr |= A_REV;
    int mx = put(x0 + 2, y0 + 1, x1 - 1, " Text ", pal.on_bg ? dim : mo);
    put(mx + 1, y0 + 1, x1 - 1, " Background ", pal.on_bg ? mo : dim);
    {  // the sample: the pick as it will look
        std::string code = std::string(pal.b ? "\x02" : "") + (pal.u ? "\x1f" : "") + (pal.i ? "\x1d" : "");
        if (pal.fg >= 0 || pal.bg >= 0) {
            char cc[12];
            snprintf(cc, sizeof cc, pal.bg >= 0 ? "\x03%02d,%02d" : "\x03%02d", pal.fg >= 0 ? pal.fg : pal_ink(pal.bg), pal.bg);
            code += cc;
        }
        put(x1 - 10, y0 + 1, x1 - 1, code + " Sample ", def);
    }
    int mark = pal.on_bg ? pal.bg : pal.fg;
    for (int n = 0; n < (pal_more ? 99 : 16); n++) {  // each one in its own color: the 16 with their numbers readable on it, the rest []
        Style sw = bs;
        sw.bg = pal_rgb(n), sw.fg = pal_light(n) ? 0x000000 : 0xffffff, sw.attr = n == mark ? A_BOLD : 0;
        int row, x;
        pal_cell(n, row, x);
        char lab[8];
        if (n < 16) snprintf(lab, sizeof lab, n == mark ? "[%02d]" : " %02d ", n);
        else snprintf(lab, sizeof lab, n == mark ? "[]" : "  ");
        put(x0 + 2 + x - (n < 16 ? 2 : 1), y0 + 2 + row, x1 - 1, lab, sw);
    }
    int sr = y0 + (pal_more ? 11 : 4);  // the row under the colors
    const char* tg[3] = {" B ", " U ", " I "};
    bool on[3] = {pal.b, pal.u, pal.i};
    for (int j = 0; j < 3; j++) put(x0 + 2 + j * 3, sr, x1 - 1, tg[j], on[j] ? mo : hs);
    put(x0 + 13, sr, x1 - 1, "text " + pal_name(pal.fg) + " · bg " + pal_name(pal.bg), dim);
    put(x0 + 2, sr + 1, x1 - 1, "←→↑↓ Tab · C-b C-_ C-] · ⏎ · Esc", dim);
    put(x0 + 2, sr + 2, x1 - 1, pal_more ? "▴ Fewer colors  PgUp" : "▾ More colors  PgDn", hs);
    put(x1 - 8, sr + 2, x1 - 1, " OK ", mo);  // puts the pick in, like Enter
}

// a click on a color picks it (the box stays: Background, B U I can follow); on Text | Background switches; on B U I toggles;
// OK puts it in
void Tui::pal_mouse(int x, int y) {
    int r = y - pal.y0, cx = x - pal.x0 - 2;
    int sr = pal_more ? 11 : 4;  // the row under the colors
    if (r == 1 && cx >= 0 && cx < 19) pal.on_bg = cx >= 7;
    else if (r >= 2 && r < sr && cx >= 0) {
        int n = r < 4 ? (cx < 32 ? (r - 2) * 8 + cx / 4 : -1) : r < 10 ? (cx < 36 ? 16 + (r - 4) * 12 + cx / 3 : -1) : (cx < 33 ? 88 + cx / 3 : -1);
        if (n < 0) return;
        (pal.on_bg ? pal.bg : pal.fg) = n;
    } else if (r == sr + 2 && x >= pal.x0 + (pal_more ? 42 : 38) - 8 && x < pal.x0 + (pal_more ? 42 : 38) - 4) pal_put();  // OK
    else if (r == sr + 2 && cx >= 0 && cx < 20) pal_key(pal_more ? PAL_PGUP : PAL_PGDN);
    else if (r == sr && cx >= 0 && cx < 9) {
        bool* t[3] = {&pal.b, &pal.u, &pal.i};
        *t[cx / 3] = !*t[cx / 3];
    }
}

// ---- right click: the nick list's and the tabs' menus (dlg 6) --------------------------------------------------
Buffer* Tui::tab_at(int x, int y) const {
    if (y >= 2 && y < 2 + top_rows && !top_tabs.empty()) {
        Buffer* r = nullptr;
        for (auto& t : top_tabs) if (t[3] == y - 2 && x - 1 >= t[0] && x - 1 < t[1] && t[2] < (int)c.bufs.size()) r = c.bufs[t[2]].get();
        return r;
    }
    if (x - 1 >= tabs_x && x - 1 < tabs_x + tabs_w && y - 2 >= 0 && y - 2 < h - 3 && tabs_from + y - 2 < (int)tab_rows.size() && tab_rows[tabs_from + y - 2] < (int)c.bufs.size())
        return c.bufs[tab_rows[tabs_from + y - 2]].get();
    return nullptr;
}

void Tui::open_settings(bool servers) {
    dlg = 3, scat.clear(), sq.clear(), ssearch = editing = false, sfocus = 1, sel = stop = sctop = 0, said.clear();
    if (servers && !c.servers.empty()) scat = "server." + c.servers[0]->name;
}

std::string Tui::word_at(int x, int y) const {  // the word on screen there, without what goes around one
    if (x < 0 || y < 0 || x >= w || y >= h || shown.size() < (size_t)(y + 1) * w) return "";
    auto ch = [&](int xx) { return shown[(size_t)y * w + xx].ch; };
    auto in = [&](int xx) { return xx >= 0 && xx < w && ch(xx) && ch(xx) != ' '; };
    if (!in(x)) return "";
    int a = x, z = x;
    while (in(a - 1)) a--;
    while (in(z + 1)) z++;
    std::string o;
    for (int xx = a; xx <= z; xx++) utf8_put(o, ch(xx));
    while (!o.empty() && strchr(",.;:!?)'\"", o.back())) o.pop_back();
    while (!o.empty() && strchr("('\"", o.front())) o.erase(0, 1);
    return o;
}

void Tui::ctx_open(int x, int y) {
    int px = x - 1, py = y - 1;
    cm = Ctx();
    if (nl_x1 > nl_x0 && px >= nl_x0 && px < nl_x1 && py > nl_y0 && py < h - 2) {
        size_t i = py - nl_y0 - 1;
        if (i < nl_names.size() && !nl_names[i].empty() && !(py == h - 3 && nl_names.size() > i + 1)) cm.buf = c.active, cm.head = nl_names[i], cm.items = c.nick_menu(c.active, nl_names[i]);
    } else if (Buffer* t = tab_at(x, y)) cm.buf = t, cm.head = t->type == BT::STATUS && t->srv ? t->srv->name : t->name, cm.items = c.tab_menu(t);
    else if (std::string w = word_at(px, py); snote_nick(c.active, w)) cm.buf = c.active, cm.head = w, cm.items = c.nick_menu(c.active, w);  // a nick in *snotices: its menu, with Kill and G-line
    if (cm.items.empty()) return;
    cm.head = clean(cm.head), cm.x = px, cm.y = py, dlg = 6;
    while (cm.sel < (int)cm.items.size() && cm.items[cm.sel].first.empty()) cm.sel++;
}

// the item's command, as the webchat runs it: "?question\ncommands" asks first, one ending in a space or ':' waits in the line, the rest go now
void Tui::ctx_run(int i) {
    if (i < 0 || i >= (int)cm.items.size() || cm.items[i].first.empty()) return;
    std::string cmd = cm.items[i].second;
    Buffer* b = cm.buf;
    bool live = false, was_ask = cm.ask;
    for (auto& x : c.bufs) live |= x.get() == b;  // the tab may have closed meanwhile
    dlg = 0;
    if (!live || cmd.empty()) return;
    if (cmd[0] == '?' && !was_ask) {
        size_t nl = cmd.find('\n');
        if (nl == std::string::npos) return;
        cm.head = clean(cmd.substr(1, nl - 1)), cm.items = {{"Yes", cmd.substr(nl + 1)}, {"No", ""}}, cm.ask = true, cm.sel = 1, dlg = 6;
        return;
    }
    if (cmd == "/keys") return open_keys();
    if (cmd == "/set" || cmd == "/servers") return open_settings(cmd == "/servers");
    if (cmd.back() == ' ' || cmd.back() == ':') { line = cmd, cur = line.size(); return; }  // you finish it
    for (auto& l : split(cmd, '\n')) if (!l.empty()) c.user_exec(b, l);
}

void Tui::ctx_key(const std::string& k) {
    int n = (int)cm.items.size();
    bool up = k == "\x1b[A" || k == "\x1bOA", down = k == "\x1b[B" || k == "\x1bOB";
    auto step = [&](int d) { for (int i = cm.sel + d; i >= 0 && i < n; i += d) if (!cm.items[i].first.empty()) { cm.sel = i; return; } };
    if (up) step(-1);
    else if (down) step(1);
    else if (k == "\r" || k == "\n" || k == " ") ctx_run(cm.sel);
    else if (cm.ask && (k == "y" || k == "Y")) ctx_run(0);
    else if (k == "\x1b" || k == "\x03" || k == "q" || k == "\x1b[D" || (cm.ask && (k == "n" || k == "N"))) dlg = 0;
}

void Tui::ctx_mouse(int bt, int x, int y) {  // the wheel moves; a click on an item runs it, anywhere else closes
    if (bt == 64 || bt == 65) return ctx_key(bt == 64 ? "\x1b[A" : "\x1b[B");
    if (bt != 0 && bt != 2) return;
    int i = y - cm.geo[1] - 1;
    if (x > cm.geo[0] && x < cm.geo[0] + cm.geo[2] - 1 && i >= 0 && i < (int)cm.items.size()) {
        if (bt == 0) ctx_run(i);
        return;
    }
    dlg = 0;
}

void Tui::draw_ctx() {
    const Theme& T = c.theme;
    Style def = T.get("default"), bs = over(T.get("menu", "nicklist"), def), ls = over(T.get("menu_border", "separator"), bs), hi = over(T.get("menu_sel", "tab_active"), bs), hd = bs;
    ls.bg = bs.bg, hd.attr |= A_BOLD;
    if (hi == bs) hi.attr |= A_REV;
    int n = (int)cm.items.size(), iw = ucols(cm.head) + 2;
    for (auto& it : cm.items) iw = std::max(iw, ucols(it.first));
    int bw = std::min(w, iw + 4), bh = std::min(h, n + 2);
    int x0 = std::clamp(cm.x, 0, w - bw), y0 = std::clamp(cm.y, 0, h - bh), x1 = x0 + bw;
    cm.geo[0] = x0, cm.geo[1] = y0, cm.geo[2] = bw, cm.geo[3] = bh;
    for (int yy = y0; yy < y0 + bh; yy++) fill(x0, yy, x1, bs), put(x0, yy, x1, "\u2502", ls), put(x1 - 1, yy, x1, "\u2502", ls);
    for (int xx = x0; xx < x1; xx++) put(xx, y0, x1, "\u2500", ls), put(xx, y0 + bh - 1, x1, "\u2500", ls);
    put(x0, y0, x1, "\u250c", ls), put(x1 - 1, y0, x1, "\u2510", ls), put(x0, y0 + bh - 1, x1, "\u2514", ls), put(x1 - 1, y0 + bh - 1, x1, "\u2518", ls);
    put(x0 + 2, y0, x1 - 1, " " + cm.head + " ", hd);
    for (int i = 0; i < n && 1 + i < bh - 1; i++) {
        int y = y0 + 1 + i;
        if (cm.items[i].first.empty()) {
            for (int xx = x0 + 1; xx < x1 - 1; xx++) put(xx, y, x1, "\u2500", ls);
            put(x0, y, x1, "\u251c", ls), put(x1 - 1, y, x1, "\u2524", ls);
            continue;
        }
        Style st = i == cm.sel ? hi : bs;
        fill(x0 + 1, y, x1 - 1, st);
        put(x0 + 2, y, x1 - 1, clean(cm.items[i].first), st);
    }
}
