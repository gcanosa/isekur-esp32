// Text helpers, lifted from iSekur (src/config.cpp, src/irc.cpp, src/web.cpp).
#include "irc.h"
#include "charsets.h"
#include <cmath>
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <arpa/inet.h>
#include <sys/socket.h>

std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}
std::vector<std::string> split(const std::string& s, char sep) {
    std::vector<std::string> o;
    for (size_t at = 0;;) {
        size_t e = s.find(sep, at);
        o.push_back(s.substr(at, e == std::string::npos ? e : e - at));
        if (e == std::string::npos) return o;
        at = e + 1;
    }
}
std::string lock_key(const std::string& ip) {
    unsigned char a[16];
    char b[64];
    if (inet_pton(AF_INET6, ip.substr(0, ip.find('%')).c_str(), a) != 1) return ip;
    if (!memcmp(a, "\0\0\0\0\0\0\0\0\0\0\xff\xff", 12)) return inet_ntop(AF_INET, a + 12, b, sizeof b) ? b : ip;  // ::ffff:1.2.3.4
    memset(a + 8, 0, 8);
    return inet_ntop(AF_INET6, a, b, sizeof b) ? std::string(b) + "/64" : ip;
}
std::string word(std::string& rest) {
    rest = trim(rest);
    bool q = !rest.empty() && rest[0] == '"' && rest.find('"', 1) != std::string::npos;
    size_t e = q ? rest.find('"', 1) : std::min(rest.find(' '), rest.size());
    std::string w = q ? rest.substr(1, e - 1) : rest.substr(0, e);
    rest = trim(rest.substr(std::min(e + q, rest.size())));
    return w;
}

Ini ini_parse(std::string_view text, bool comments) {
    Ini ini;
    std::string sec;
    while (!text.empty()) {
        size_t nl = std::min(text.find('\n'), text.size());
        std::string line = trim(std::string(text.substr(0, nl)));
        text.remove_prefix(std::min(nl + 1, text.size()));
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        if (line[0] == '[' && line.back() == ']') { ini[sec = line.substr(1, line.size() - 2)]; continue; }
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string v = line.substr(eq + 1);
        if (comments) v.erase(std::min({v.find(" ;"), v.find("\t;"), v.size()}));
        ini[sec][trim(line.substr(0, eq))] = trim(v);
    }
    return ini;
}
std::string ini_write(const Ini& ini) {
    std::string o;
    for (auto& [sec, kv] : ini) {
        o += "[" + sec + "]\n";
        for (auto& [k, v] : kv) o += k + " = " + v + "\n";
    }
    return o;
}

// ---- themes ----------------------------------------------------------------
static RGB xterm256_rgb(int i) {
    static const RGB base[16] = {0x000000, 0x800000, 0x008000, 0x808000, 0x000080, 0x800080,
                                 0x008080, 0xc0c0c0, 0x808080, 0xff0000, 0x00ff00, 0xffff00,
                                 0x0000ff, 0xff00ff, 0x00ffff, 0xffffff};
    if (i < 16) return base[i];
    if (i < 232) {
        i -= 16;
        auto v = [](int x) { return x ? 55 + x * 40 : 0; };
        return v(i / 36) << 16 | v(i / 6 % 6) << 8 | v(i % 6);
    }
    int g = 8 + (i - 232) * 10;
    return g << 16 | g << 8 | g;
}

RGB parse_color(const std::string& s) {
    static const std::map<std::string, RGB> names = {
        {"black", 0x000000},   {"red", 0xcd3131},     {"green", 0x0dbc79},
        {"yellow", 0xe5e510},  {"blue", 0x2472c8},    {"magenta", 0xbc3fbc},
        {"cyan", 0x11a8cd},    {"white", 0xe5e5e5},   {"grey", 0x808080},
        {"gray", 0x808080},    {"orange", 0xff8700},  {"pink", 0xff5fd7},
        {"purple", 0x8700ff},  {"brightwhite", 0xffffff}};
    if (s.empty() || s == "default") return -1;
    if (s[0] == '#' && s.size() == 7) return (RGB)strtol(s.c_str() + 1, nullptr, 16);
    if (isdigit((unsigned char)s[0])) return xterm256_rgb(atoi(s.c_str()) & 255);
    auto it = names.find(s);
    return it == names.end() ? -1 : it->second;
}

std::string rgb_hex(RGB c) {
    if (c < 0) return "";
    char b[8];
    snprintf(b, sizeof b, "#%06x", (unsigned)c & 0xffffff);
    return b;
}

Style Theme::get(const std::string& k, const char* other) const {
    auto it = el.find(k);
    if (it == el.end()) it = el.find(other);
    if (it == el.end()) it = el.find("default");
    return it == el.end() ? Style{} : it->second;
}
std::string Theme::lay(const std::string& k, const std::string& def) const {
    auto it = layout.find(k);
    return it == layout.end() ? def : it->second;
}
static Style parse_style(std::string v) {
    Style st;
    int n = 0;
    for (std::string t = word(v); !t.empty(); t = word(v)) {
        if (t == "bold") st.attr |= A_BOLD;
        else if (t == "italic") st.attr |= A_ITALIC;
        else if (t == "underline") st.attr |= A_UNDER;
        else if (t == "reverse") st.attr |= A_REV;
        else if (t == "dim") st.attr |= A_DIM;
        else if (n == 0) st.fg = parse_color(t), n++;
        else if (n == 1) st.bg = parse_color(t), n++;
    }
    return st;
}
std::string_view themes_blob;
std::string user_themes;
static bool mirc_colors = true;
static void each_theme(std::string_view blob, const std::function<void(std::string, std::string_view)>& f) {
    for (size_t at = blob.rfind("%%", 0) == 0 ? 0 : blob.find("\n%%"); at != std::string_view::npos;) {
        if (blob[at] == '\n') at++;
        size_t nl = blob.find('\n', at);
        if (nl == std::string_view::npos) break;
        size_t next = blob.find("\n%%", nl);
        f(trim(std::string(blob.substr(at + 2, nl - at - 2))), blob.substr(nl, next == std::string_view::npos ? next : next - nl));
        at = next == std::string_view::npos ? next : next + 1;
    }
}
std::vector<std::string> theme_names() {
    static std::vector<std::string> ours;  // the built-in ones: 120 KB of flash to read through, once and not for every browser that comes
    static const char* of = nullptr;
    if (of != themes_blob.data()) of = themes_blob.data(), ours.clear(), each_theme(themes_blob, [&](std::string n, std::string_view) { ours.push_back(n); });
    std::vector<std::string> v = ours;
    each_theme(user_themes, [&](std::string n, std::string_view) { v.push_back(n); });
    std::sort(v.begin(), v.end());
    return v;
}
bool load_theme(const std::string& name, Theme& out) {
    bool ok = false;
    auto take = [&](std::string n, std::string_view text) {
        if (n != name) return;
        Ini ini = ini_parse(text, true);
        Theme t;
        t.name = n;
        for (auto& [k, v] : ini["colors"]) t.el[k] = parse_style(v);
        std::string pal = ini["nicks"]["palette"];
        for (std::string c = word(pal); !c.empty(); c = word(pal)) t.nicks.push_back(parse_color(c));
        t.layout = ini["layout"], t.formats = ini["formats"];
        t.self_nick = parse_color(t.lay("self_nick", ""));  // tools/pack.py's
        t.star = star_style(t);
        mirc_colors = t.lay("mirc_colors", "on") != "off";
        out = t, ok = true;
    };
    each_theme(themes_blob, take), each_theme(user_themes, take);
    return ok;
}
std::vector<std::pair<std::string, bool>> bar_format(const std::string& in, const std::map<std::string, std::string>& vars) {
    struct Group { std::vector<std::pair<std::string, bool>> runs; bool drop = false; };
    std::vector<Group> open(1);
    auto lit = [&](char ch) {
        auto& r = open.back().runs;
        if (r.empty() || r.back().second) r.push_back({"", false});
        r.back().first += ch;
    };
    auto close = [&](bool keep) {
        Group g = std::move(open.back());
        open.pop_back();
        if (keep) open.back().runs.insert(open.back().runs.end(), g.runs.begin(), g.runs.end());
    };
    for (size_t i = 0; i < in.size();) {
        size_t e = i + 1;
        if (in[i] == '\\' && e < in.size() && (in[e] == '{' || in[e] == '}')) { lit(in[e]), i += 2; continue; }  // \{ : a brace to show
        while (in[i] == '$' && e < in.size() && isalpha((unsigned char)in[e])) e++;
        auto v = in[i] == '$' ? vars.find(in.substr(i + 1, e - i - 1)) : vars.end();
        if (v != vars.end()) {
            if (v->second.empty()) open.back().drop = true;
            else open.back().runs.push_back({v->second, true});
            i = e;
        } else if (in[i] == '{') open.push_back({}), i++;
        else if (in[i] == '}' && open.size() > 1) close(!open.back().drop), i++;
        else lit(in[i++]);
    }
    while (open.size() > 1) close(true);  // never closed: what it holds stays
    return open[0].runs;
}
RGB nick_rgb(const Theme& t, const std::string& nick) {
    if (t.nicks.empty()) return -1;
    unsigned h = 5381;
    for (char ch : irc_lower(nick)) h = h * 33 + (unsigned char)ch;
    return t.nicks[h % t.nicks.size()];
}

// ---- UTF-8 -----------------------------------------------------------------
uint32_t utf8_next(const std::string& s, size_t& i) {
    unsigned char c = (unsigned char)s[i];
    int n = c < 0x80 ? 0 : (c >> 5) == 6 ? 1 : (c >> 4) == 14 ? 2 : (c >> 3) == 30 ? 3 : -1;
    if (n > 0 && i + n < s.size()) {
        static const uint32_t minv[4] = {0, 0x80, 0x800, 0x10000};  // reject overlongs
        uint32_t cp = c & (0x3f >> n);
        int k = 1;
        for (; k <= n && ((unsigned char)s[i + k] & 0xc0) == 0x80; k++)
            cp = cp << 6 | ((unsigned char)s[i + k] & 0x3f);
        if (k > n && cp >= minv[n] && cp <= 0x10ffff && !(cp >= 0xd800 && cp <= 0xdfff)) {
            i += n + 1;
            return cp;
        }
    }
    i++;
    return c;  // ASCII, or an invalid byte read as Latin-1
}

void utf8_put(std::string& o, uint32_t cp) {
    if (cp < 0x80) o += (char)cp;
    else if (cp < 0x800) o += (char)(0xc0 | cp >> 6), o += (char)(0x80 | (cp & 0x3f));
    else if (cp < 0x10000)
        o += (char)(0xe0 | cp >> 12), o += (char)(0x80 | (cp >> 6 & 0x3f)),
            o += (char)(0x80 | (cp & 0x3f));
    else
        o += (char)(0xf0 | cp >> 18), o += (char)(0x80 | (cp >> 12 & 0x3f)),
            o += (char)(0x80 | (cp >> 6 & 0x3f)), o += (char)(0x80 | (cp & 0x3f));
}

// ponytail: the common wide and zero-width ranges, not the whole Unicode table
int cp_width(uint32_t c) {
    if (c < 0x300) return 1;
    if (c <= 0x36f || (c >= 0x200b && c <= 0x200f) || (c >= 0x202a && c <= 0x202e) || (c >= 0x2060 && c <= 0x2069) || (c >= 0x20d0 && c <= 0x20ff) ||
        (c >= 0xfe00 && c <= 0xfe0f) || c == 0xfeff || (c >= 0xe0000 && c <= 0xe01ef)) return 0;
    return (c >= 0x1100 && c <= 0x115f) || (c >= 0x2e80 && c <= 0xa4cf && c != 0x303f) || (c >= 0xac00 && c <= 0xd7a3) || (c >= 0xf900 && c <= 0xfaff) ||
                   (c >= 0xfe30 && c <= 0xfe6f) || (c >= 0xff00 && c <= 0xff60) || (c >= 0xffe0 && c <= 0xffe6) || (c >= 0x1f300 && c <= 0x1f64f) ||
                   (c >= 0x1f680 && c <= 0x1f6ff) || (c >= 0x1f900 && c <= 0x1faff) || (c >= 0x20000 && c <= 0x3fffd) ? 2 : 1;
}

// ---- mIRC formatting -------------------------------------------------------
static const RGB mirc_pal[99] = {
    0xffffff, 0x000000, 0x00007f, 0x009300, 0xff0000, 0x7f0000, 0x9c009c, 0xfc7f00, 0xffff00,
    0x00fc00, 0x009393, 0x00ffff, 0x0000fc, 0xff00ff, 0x7f7f7f, 0xd2d2d2, 0x470000, 0x472100,
    0x474700, 0x324700, 0x004700, 0x00472c, 0x004747, 0x002747, 0x000047, 0x2e0047, 0x470047,
    0x47002a, 0x740000, 0x743a00, 0x747400, 0x517400, 0x007400, 0x007449, 0x007474, 0x004074,
    0x000074, 0x4b0074, 0x740074, 0x740045, 0xb50000, 0xb56300, 0xb5b500, 0x7db500, 0x00b500,
    0x00b571, 0x00b5b5, 0x0063b5, 0x0000b5, 0x7500b5, 0xb500b5, 0xb5006b, 0xff0000, 0xff8c00,
    0xffff00, 0xb2ff00, 0x00ff00, 0x00ffa0, 0x00ffff, 0x008cff, 0x0000ff, 0xa500ff, 0xff00ff,
    0xff0098, 0xff5959, 0xffb459, 0xffff71, 0xcfff60, 0x6fff6f, 0x65ffc9, 0x6dffff, 0x59b4ff,
    0x5959ff, 0xc459ff, 0xff66ff, 0xff59bc, 0xff9c9c, 0xffd39c, 0xffff9c, 0xe2ff9c, 0x9cff9c,
    0x9cffdb, 0x9cffff, 0x9cd3ff, 0x9c9cff, 0xdc9cff, 0xff9cff, 0xff94d3, 0x000000, 0x131313,
    0x282828, 0x363636, 0x4d4d4d, 0x656565, 0x818181, 0x9f9f9f, 0xbcbcbc, 0xe2e2e2, 0xffffff};

void mirc_walk(const std::string& s, Style base,
               const std::function<void(uint32_t, const Style&)>& f) {
    Style st = base;
    size_t i = 0;
    auto num = [&](int& out) {  // up to 2 digits
        if (i < s.size() && isdigit((unsigned char)s[i])) {
            out = s[i++] - '0';
            if (i < s.size() && isdigit((unsigned char)s[i])) out = out * 10 + s[i++] - '0';
            return true;
        }
        return false;
    };
    auto hex = [&](RGB& out) {
        if (i + 6 > s.size()) return false;
        for (int k = 0; k < 6; k++)
            if (!isxdigit((unsigned char)s[i + k])) return false;
        out = (RGB)strtol(s.substr(i, 6).c_str(), nullptr, 16);
        i += 6;
        return true;
    };
    while (i < s.size()) {
        unsigned char c = (unsigned char)s[i];
        switch (c) {
        case 0x02: st.attr ^= A_BOLD; i++; continue;
        case 0x1d: st.attr ^= A_ITALIC; i++; continue;
        case 0x1f: st.attr ^= A_UNDER; i++; continue;
        case 0x16: st.attr ^= A_REV; i++; continue;
        case 0x1e: case 0x11: i++; continue;  // strikethrough, monospace: ignored
        case 0x0f: st = base; i++; continue;
        case 0x03: {
            i++;
            int fg, bg;
            if (!num(fg)) { st.fg = base.fg, st.bg = base.bg; continue; }
            if (fg < 99) st.fg = mirc_pal[fg];
            else st.fg = base.fg;
            if (i + 1 < s.size() && s[i] == ',' && isdigit((unsigned char)s[i + 1])) {
                i++;
                num(bg);
                st.bg = bg < 99 ? mirc_pal[bg] : base.bg;
            }
            if (!mirc_colors) st.fg = base.fg, st.bg = base.bg;
            continue;
        }
        case 0x04: {
            i++;
            RGB fg, bg;
            if (!hex(fg)) { st.fg = base.fg, st.bg = base.bg; continue; }
            st.fg = fg;
            if (i < s.size() && s[i] == ',') {
                i++;
                if (hex(bg)) st.bg = bg;
            }
            if (!mirc_colors) st.fg = base.fg, st.bg = base.bg;
            continue;
        }
        }
        uint32_t cp = utf8_next(s, i);
        if (cp < 0x20) continue;
        f(cp, st);
    }
}

// ---- JSON ------------------------------------------------------------------
std::string json_str(const std::string& s) {
    std::string o;
    o.reserve(s.size() + 2);
    o += '"';
    for (size_t i = 0; i < s.size();) {
        size_t from = i;  // plain ASCII in one piece
        while (i < s.size() && (unsigned char)s[i] >= 0x20 && (unsigned char)s[i] < 0x80 && s[i] != '"' && s[i] != '\\') i++;
        o.append(s, from, i - from);
        if (i == s.size()) break;
        uint32_t cp = utf8_next(s, i);  // invalid bytes become Latin-1: always valid UTF-8 out
        if (cp == '"') o += "\\\"";
        else if (cp == '\\') o += "\\\\";
        else if (cp < 0x20) {
            char b[8];
            snprintf(b, sizeof b, "\\u%04x", (unsigned)cp);
            o += b;
        } else utf8_put(o, cp);
    }
    return o + "\"";
}
std::map<std::string, std::string> json_flat(const std::string& s) {
    std::map<std::string, std::string> m;
    size_t i = 0;
    auto ws = [&]() { while (i < s.size() && isspace((unsigned char)s[i])) i++; };
    auto str = [&](std::string& out) {
        if (i >= s.size() || s[i] != '"') return false;
        i++;
        while (i < s.size() && s[i] != '"') {
            char ch = s[i++];
            if (ch != '\\') { out += ch; continue; }
            if (i >= s.size()) return false;
            char e = s[i++];
            if (e == 'n') out += '\n';
            else if (e == 't') out += '\t';
            else if (e == 'r') out += '\r';
            else if (e == 'b' || e == 'f') {}
            else if (e == 'u') {
                if (i + 4 > s.size()) return false;
                uint32_t cp = (uint32_t)strtoul(s.substr(i, 4).c_str(), nullptr, 16);
                i += 4;
                if (cp >= 0xd800 && cp < 0xdc00 && i + 6 <= s.size() && s[i] == '\\' && s[i + 1] == 'u') {
                    uint32_t lo = (uint32_t)strtoul(s.substr(i + 2, 4).c_str(), nullptr, 16);
                    if (lo >= 0xdc00 && lo < 0xe000) cp = 0x10000 + ((cp - 0xd800) << 10) + (lo - 0xdc00), i += 6;
                }
                utf8_put(out, cp);
            } else out += e;
        }
        return i++ < s.size();
    };
    ws();
    if (i >= s.size() || s[i++] != '{') return m;
    for (;;) {
        ws();
        std::string k, v;
        if (!str(k)) return m;
        ws();
        if (i >= s.size() || s[i++] != ':') return m;
        ws();
        if (i < s.size() && s[i] == '"') { if (!str(v)) return m; }
        else while (i < s.size() && s[i] != ',' && s[i] != '}' && !isspace((unsigned char)s[i])) v += s[i++];
        m[k] = v;
        ws();
        if (i >= s.size() || s[i] != ',') break;
        i++;
    }
    return m;
}

// ---- IRC -------------------------------------------------------------------
const std::string& Msg::p(size_t i) const {
    static const std::string empty;
    return i < params.size() ? params[i] : empty;
}
std::string iso_time(time_t t, const char* frac) {  // server-time: 2026-12-15T07:30:09.000Z
    tm g;
    gmtime_r(&t, &g);
    char b[40];
    strftime(b, sizeof b, "%Y-%m-%dT%H:%M:%S", &g);
    return b + std::string(frac);
}
std::string escape_tag(const std::string& v) {
    std::string o;
    for (char c : v) o += c == ';' ? "\\:" : c == ' ' ? "\\s" : c == '\\' ? "\\\\" : c == '\r' ? "\\r" : c == '\n' ? "\\n" : std::string(1, c);
    return o;
}
std::string unb64(const std::string& s) {
    std::string o;
    uint32_t v = 0;
    int n = 0;
    for (char c : s) {
        const char* T = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        const char* p = c ? strchr(T, c) : nullptr;
        if (!p) { if (c == '=') break; continue; }
        v = v << 6 | (uint32_t)(p - T);
        if ((n += 6) >= 8) n -= 8, o += (char)(v >> n & 255);
    }
    return o;
}
static std::string unescape_tag(const std::string& v) {
    std::string o;
    for (size_t i = 0; i < v.size(); i++) {
        if (v[i] != '\\') { o += v[i]; continue; }
        if (++i >= v.size()) break;
        char c = v[i];
        o += c == ':' ? ';' : c == 's' ? ' ' : c == 'r' ? '\r' : c == 'n' ? '\n' : c;
    }
    return o;
}
bool irc_parse(const std::string& line, Msg& m) {
    m = Msg{};
    size_t i = 0, n = line.size();
    auto word = [&]() {
        size_t sp = line.find(' ', i);
        if (sp == std::string::npos) sp = n;
        std::string w = line.substr(i, sp - i);
        i = sp;
        while (i < n && line[i] == ' ') i++;
        return w;
    };
    if (i < n && line[i] == '@') {
        i++;
        for (auto& t : split(word(), ';')) {
            size_t eq = t.find('=');
            if (eq == std::string::npos) m.tags[t] = "";
            else m.tags[t.substr(0, eq)] = unescape_tag(t.substr(eq + 1));
        }
    }
    if (i < n && line[i] == ':') {
        i++;
        m.prefix = word();
        m.nick = m.prefix.substr(0, m.prefix.find('!'));
    }
    m.cmd = word();
    for (auto& c : m.cmd) c = (char)toupper((unsigned char)c);
    while (i < n) {
        if (line[i] == ':') { m.params.push_back(line.substr(i + 1)); break; }
        m.params.push_back(word());
    }
    return !m.cmd.empty();
}
std::string irc_lower(const std::string& s) {  // rfc1459
    std::string o = s;
    for (auto& c : o)
        if (c >= 'A' && c <= ']') c = (char)(c + 32);
        else if (c == '~') c = '^';
    return o;
}
std::string b64(const std::string& s) {
    static const char T[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string o;
    for (size_t i = 0; i < s.size(); i += 3) {
        uint32_t v = (uint8_t)s[i] << 16 | (i + 1 < s.size() ? (uint8_t)s[i + 1] << 8 : 0) | (i + 2 < s.size() ? (uint8_t)s[i + 2] : 0);
        o += T[v >> 18], o += T[v >> 12 & 63], o += i + 1 < s.size() ? T[v >> 6 & 63] : '=', o += i + 2 < s.size() ? T[v & 63] : '=';
    }
    return o;
}
// localtime_r reads the TZ rule again at each call here, sscanf and all, and every line drawn or sent has a time: asked once
// for each quarter of an hour, no zone changes its clock inside one. Under core.mu, as all that calls it
static unsigned tz_gen = 0;  // one more when the zone changes
static void local_tm(time_t t, tm& out) {
    static std::string tz;
    static time_t from = -1;
    static tm at;
    const char* e = getenv("TZ");
    if (time_t q = t - t % 900; q != from || tz != (e ? e : "")) {
        if (tz != (e ? e : "")) tz = e ? e : "", tz_gen++;
        from = q, localtime_r(&q, &at);
    }
    if (t < 0 || at.tm_sec || at.tm_min % 15) { localtime_r(&t, &out); return; }  // a zone of its own making
    out = at, out.tm_min += (int)(t - from) / 60, out.tm_sec = (int)(t - from) % 60;
}
std::string fmt_time(time_t t, const std::string& fmt) {
    if (fmt == "off") return "";  // timestamp = off: no time on the lines
    char buf[64];
    tm lt;
    local_tm(t, lt);
    std::string o;
    for (size_t i = 0;; i++) {  // %H:%M, nearly always: without strftime, which goes through printf
        if (i >= fmt.size()) { if (o.size() < sizeof buf) return o; break; }
        if (fmt[i] != '%') { o += fmt[i]; continue; }
        char c = i + 1 < fmt.size() ? fmt[++i] : 0;
        int v = c == 'H' ? lt.tm_hour : c == 'M' ? lt.tm_min : c == 'S' ? lt.tm_sec : -1;
        if (v < 0) break;
        o += (char)('0' + v / 10), o += (char)('0' + v % 10);
    }
    return strftime(buf, sizeof buf, fmt.c_str(), &lt) ? buf : "";
}
time_t parse_server_time(const std::string& s) {  // 2026-12-14T20:38:22.000Z
    if (s.size() < 19 || s[4] != '-' || s[7] != '-' || s[10] != 'T' || s[13] != ':' || s[16] != ':') return 0;
    auto num = [&](size_t at, size_t n) {  // by hand: every line has one, and sscanf is slow here
        int v = 0;
        for (; n--; at++) v = s[at] >= '0' && s[at] <= '9' && v >= 0 ? v * 10 + s[at] - '0' : -1;
        return v;
    };
    int y = num(0, 4), mo = num(5, 2), d = num(8, 2), h = num(11, 2), mi = num(14, 2), se = num(17, 2);
    if (y < 2000 || y > 2100 || mo < 1 || mo > 12 || d < 0 || h < 0 || mi < 0 || se < 0) return 0;
    y -= mo <= 2;  // days from civil: newlib has no timegm
    int era = y / 400, yoe = y - era * 400, doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1, doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return (time_t)(era * 146097LL + doe - 719468) * 86400 + h * 3600 + mi * 60 + se;
}

// the badge of iSekur's own notices: the theme's [colors] note, else made from hilight (white or black text, whichever reads)
Style note_style(const Theme& t) {
    if (t.el.count("note")) return t.get("note");
    Style h = t.get("hilight"), d = t.get("default");
    bool plain = h.fg < 0 && h.bg < 0;
    if (plain) return {-1, -1, A_REV | A_BOLD};
    RGB bg = h.bg >= 0 && h.bg != d.bg ? h.bg : h.fg >= 0 ? h.fg : 0xc2185b;
    auto lin = [](int v) { double c = v / 255.0; return c <= 0.03928 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4); };
    double l = 0.2126 * lin(bg >> 16 & 255) + 0.7152 * lin(bg >> 8 & 255) + 0.0722 * lin(bg & 255);
    return {(1.05 / (l + .05) >= (l + .05) / .05) ? 0xffffff : 0x000000, bg, A_BOLD};
}

// 28s, 1h2m5s, 3d4h5m: iSekur's fmt_dur
std::string fmt_dur(long up) {
    std::string u;
    const std::pair<long, const char*> units[] = {{2592000, "mo"}, {86400, "d"}, {3600, "h"}, {60, "m"}, {1, "s"}};
    bool days = up >= 86400;
    for (auto& [n, name] : units)
        if ((!u.empty() || up >= n || n == 1) && !(n == 1 && days)) u += std::to_string(up / n) + name, up %= n;
    return u;
}
std::string mirc_strip(const std::string& s) {  // the text without colors, bold and the rest
    std::string o;
    mirc_walk(s, {}, [&](uint32_t c, const Style&) { utf8_put(o, c); });
    return o;
}
// "30", "30m", "2h", "1d12h": seconds; 0 if it isn't one. A bare number is minutes after units, as iSekur's /ignore -u
long long parse_span(const std::string& w) {
    static const long long mult[] = {1, 60, 3600, 86400, 604800};
    long long t = 0, n = -1;
    for (char c : w) {
        if (isdigit((unsigned char)c)) n = (n < 0 ? 0 : n) * 10 + (c - '0');
        else if (const char* u = c ? strchr("smhdw", c) : nullptr; u && n >= 0) t += n * mult[u - "smhdw"], n = -1;
        else return 0;
        if (n > 100000000 || t > 100000000LL * 604800) return 0;
    }
    return n < 0 ? t : t + n * 60;
}
// /ignore's entries, "mask,types=epoch" as iSekur keeps them: "=epoch" and ",types" can't be part of a mask (no = or , in nicks or hosts)
std::string ign_mask(const std::string& e, time_t* until, std::string* types) {
    size_t eq = e.rfind('=');
    bool timed = eq != std::string::npos && eq + 1 < e.size() && e.find_first_not_of("0123456789", eq + 1) == std::string::npos;
    if (until) *until = timed ? (time_t)atoll(e.c_str() + eq + 1) : 0;
    std::string m = timed ? e.substr(0, eq) : e;
    size_t c = m.find(',');
    if (types) *types = c == std::string::npos ? "pcntid" : m.substr(c + 1);
    return m.substr(0, c);
}
// mIRC's mask types: 0 *!user@host 1 *!*user@host 2 *!*@host 3 *!*user@*.host 4 *!*@*.host, 5-9 the same with the nick
std::string ign_addr(const std::string& nick, const std::string& uh, int type) {
    size_t at = uh.find('@');
    std::string user = at == std::string::npos ? "*" : uh.substr(0, at), host = uh.substr(at == std::string::npos ? 0 : at + 1);
    if (!user.empty() && user[0] == '~') user.erase(0, 1);
    int t = type % 5;
    if (t >= 3) {  // *.domain: an IP keeps its first three parts, a name loses its first
        bool ip = host.find_first_not_of("0123456789.") == std::string::npos;
        size_t d = ip ? host.rfind('.') : host.find('.');
        if (d != std::string::npos && (ip || host.find('.', d + 1) != std::string::npos)) host = ip ? host.substr(0, d) + ".*" : "*" + host.substr(d);
    }
    std::string u = t == 0 ? uh.substr(0, at == std::string::npos ? 0 : at) : t == 2 || t == 4 ? "*" : "*" + user;
    return (type >= 5 ? nick : "*") + "!" + u + "@" + host;
}

// legacy charsets: [server.x] encoding = iso-8859-9 etc. Inside it is always UTF-8; only the wire changes
static const Charset* charset(const std::string& n) {
    std::string l = irc_lower(n);
    for (auto& c : CHARSETS) if (l == c.name) return &c;
    return nullptr;
}
bool legacy_charset_ok(const std::string& n) { return charset(n); }
std::string from_legacy(const std::string& in, const std::string& cs) {
    const Charset* c = charset(cs);
    if (!c) return in;
    std::string o;
    for (unsigned char b : in) {
        uint32_t u = b < 0x80 ? b : c->hi[b - 0x80];
        if (!u) u = '?';
        if (u < 0x80) o += (char)u;
        else if (u < 0x800) o += (char)(0xc0 | u >> 6), o += (char)(0x80 | (u & 0x3f));
        else o += (char)(0xe0 | u >> 12), o += (char)(0x80 | (u >> 6 & 0x3f)), o += (char)(0x80 | (u & 0x3f));
    }
    return o;
}
std::string to_legacy(const std::string& in, const std::string& cs) {
    const Charset* c = charset(cs);
    if (!c) return in;
    std::string o;
    for (size_t i = 0; i < in.size();) {
        uint32_t u = utf8_next(in, i);
        if (u < 0x80) { o += (char)u; continue; }
        int b = -1;
        for (int k = 0; k < 128 && b < 0; k++) if (c->hi[k] == u) b = 0x80 + k;
        o += b < 0 ? '?' : (char)b;
    }
    return o;
}

Day day_of(time_t t) {
    static Day last{0, ""};  // mostly the same one, and mktime is as slow as localtime_r
    static int year = -1, yday = -1;
    static unsigned gen = 0;
    tm lt;
    local_tm(t, lt);
    if (lt.tm_year == year && lt.tm_yday == yday && gen == tz_gen) return last;
    year = lt.tm_year, yday = lt.tm_yday, gen = tz_gen;
    char buf[32];
    last.name = strftime(buf, sizeof buf, "%a %d %b", &lt) ? buf : "";
    lt.tm_hour = lt.tm_min = lt.tm_sec = 0, lt.tm_isdst = -1, lt.tm_mday++;
    last.end = mktime(&lt);
    return last;
}
