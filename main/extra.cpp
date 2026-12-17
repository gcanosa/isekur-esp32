// What iSekur has as plugins, built in here and off until /set <name>.enabled on (the screensaver: an idle time):
// autoaway, preview, screensaver, twilight and (plugins.cpp) autosort, awaylog, keepnick, seen, remind, pmguard, pasteguard and push. Everything runs under Core::mu.
#include "irc.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include "zones.inc"

bool Core::attached() const { return screens || cast; }
void Core::poke(bool move) {  // someone is here: a key (or only the mouse)
    moved_at = now_ms();
    if (!move) key_at = moved_at;
    if (!saver.empty()) {
        saver.clear(), ver++, cast ? cast("{\"t\":\"ss\",\"on\":false}") : void();
        if (!locked && on("screensaver", "lock") && lock_on()) set_lock(true, false);  // waking asks for the password
    }
}

// ---- autoaway: away with nobody attached (console, webchat or bouncer), or after `idle` minutes without a key; back when you send something ----
static void autoaway(Core& c) {
    long long now = c.now_ms();
    // a bouncer client is somebody on too, as iSekur's
    bool here = c.attached() || std::any_of(c.bncs.begin(), c.bncs.end(), [](auto& b) { return b->on && !b->done; });
    if (here) c.gone_at = now;
    long idle = atol(c.opt("autoaway", "idle").c_str()) * 60000, limit = idle ? idle : atol(c.opt("autoaway", "grace").c_str()) * 1000;
    bool want = c.on("autoaway", "enabled") && ((!here && now - c.gone_at >= limit) || (idle && now - (c.on("autoaway", "mouse") ? c.moved_at : c.key_at) >= idle));
    for (auto& s : c.servers) {
        if (s->state != SS::CONNECTED) continue;
        auto announce = [&](const char* key, const std::string& text) {  // "/me is away" in the channels
            if (c.on("autoaway", key))
                for (auto& b : c.bufs) if (b->srv == s.get() && b->type == BT::CHANNEL && b->joined) c.say(b.get(), text, LK::ACTION);
        };
        if (want && !s->away && !s->auto_away) s->auto_away = true, c.send(s.get(), "AWAY :" + c.opt("autoaway", "message")), announce("announce_away", "is away: " + c.opt("autoaway", "message"));
        else if (!want && s->auto_away && (c.spoke || !c.on("autoaway", "enabled"))) s->auto_away = false, c.send(s.get(), "AWAY"), announce("announce_back", "is back");
    }
    c.spoke = false;
}

// ---- twilight: warmer colors at night ------------------------------------------
double sun_altitude(time_t t, double lat, double lon) {  // degrees above the horizon (the sunrise equation, good to ~0.3 degrees)
    const double R = M_PI / 180;
    double d = t / 86400.0 + 2440587.5 - 2451545.0, M = (357.5291 + 0.98560028 * d) * R;
    double L = M + (1.9148 * sin(M) + 0.02 * sin(2 * M) + 0.0003 * sin(3 * M) + 180 + 102.9372) * R;
    double noon = 0.0053 * sin(M) - 0.0069 * sin(2 * L), H = (d - noon + lon / 360) * 2 * M_PI, sd = sin(L) * sin(23.4397 * R);
    return asin(sin(lat * R) * sd + cos(lat * R) * sqrt(1 - sd * sd) * cos(H)) / R;
}
bool parse_place(const std::string& s, double& lat, double& lon) {
    char end;
    return sscanf(s.c_str(), " %lf , %lf %c", &lat, &lon, &end) == 2 && std::abs(lat) <= 90 && std::abs(lon) <= 180;
}
int parse_hhmm(const std::string& s) {  // minutes, -1 if it isn't one
    int h, m;
    char end;
    return sscanf(s.c_str(), "%2d:%2d%c", &h, &m, &end) == 2 && h >= 0 && h < 24 && m >= 0 && m < 60 ? h * 60 + m : -1;
}
static double smooth(double f) { f = std::clamp(f, 0.0, 1.0); return f * f * (3 - 2 * f); }
double Core::night(time_t t) const {  // 0 day .. 1 night, changing over about an hour around sunset and sunrise
    if (t < 1700000000) return 0;     // no clock yet
    std::string mode = opt("twilight", "mode");
    if (mode == "always") return 1;
    double lat, lon;
    double ramp = std::clamp(atof(opt("twilight", "ramp").c_str()), 0.0, 240.0), half = ramp / 2;  // minutes of change around the middle
    if (mode == "sun" && parse_place(opt("twilight", "location"), lat, lon)) {
        double alt = sun_altitude(t, lat, lon);
        return ramp == 0 ? alt < -0.83 : smooth((4 - alt) / (9.66 * ramp / 60));  // the middle: sunset, -0.83
    }
    tm l;
    if (std::string o = opt("twilight", "utc_offset"); !o.empty()) {  // hours from UTC, where you are
        time_t u = t + (time_t)(atof(o.c_str()) * 3600);
        gmtime_r(&u, &l);
    } else localtime_r(&t, &l);
    double now = l.tm_hour * 60 + l.tm_min, a = parse_hhmm(opt("twilight", "start")), b = parse_hhmm(opt("twilight", "end"));
    auto off = [](double x) { return x - 1440 * std::floor(x / 1440 + 0.5); };  // -720..720
    double in = off(now - a), out = off(now - b);
    if (half > 0 && std::abs(in) < half && std::abs(in) <= std::abs(out)) return smooth((in + half) / ramp);
    if (half > 0 && std::abs(out) < half) return 1 - smooth((out + half) / ramp);
    return a < b ? now >= a && now < b : now >= a || now < b;
}
static void kelvin(double K, double dim, float* out) {  // Tanner Helland's fit of a black body; 6500: no change
    auto raw = [](double k, double* c) {
        double t = k / 100;
        c[0] = t <= 66 ? 255 : 329.698727446 * pow(t - 60, -0.1332047592);
        c[1] = t <= 66 ? 99.4708025861 * log(t) - 161.1195681661 : 288.1221695283 * pow(t - 60, -0.0755148492);
        c[2] = t >= 66 ? 255 : t <= 19 ? 0 : 138.5177312231 * log(t - 10) - 305.0447927307;
    };
    double a[3], b[3];
    raw(std::clamp(K, 1000.0, 6500.0), a), raw(6500, b);
    for (int i = 0; i < 3; i++) out[i] = (float)(std::clamp(a[i] / b[i], 0.0, 1.0) * (1 - dim));
}
static void twilight(Core& c) {  // once a second
    long long now = c.now_ms();
    double n = !c.on("twilight", "enabled") || now < c.tw_off ? 0 : c.night(time(nullptr));
    double day = std::clamp(atof(c.opt("twilight", "day").c_str()), 1000.0, 6500.0), dim = std::clamp(atof(c.opt("twilight", "dim").c_str()), 0.0, 60.0) / 100, K = day + (atof(c.opt("twilight", "night").c_str()) - day) * n;
    if (c.tw_hold) K = c.tw_hold, n = 1;
    bool preview = now < c.tw_preview + 8000;
    if (now < c.tw_preview) K = atof(c.opt("twilight", "night").c_str()), n = 1;
    float to[3];
    kelvin(K, dim * n, to);
    float far = 0, step = preview ? 0.15f : (float)std::clamp(1 / std::max(1.0, atof(c.opt("twilight", "fade").c_str())), 0.002, 1.0);  // fade seconds for a whole change: never a jump in a dark room
    for (int i = 0; i < 3; i++) far = std::max(far, std::abs(to[i] - c.tint[i]));
    if (far < (c.tw_moving ? 0.0005f : 0.012f)) { c.tw_moving = false; return; }
    c.tw_moving = true;
    for (int i = 0; i < 3; i++) c.tint[i] += std::clamp(to[i] - c.tint[i], -step, step);
    c.ver++, c.tint_ver++;
    if (c.cast) c.cast(c.web_theme());
}
bool Core::tinted() const { return tint[0] < 0.995f || tint[1] < 0.995f || tint[2] < 0.995f; }
Style Core::shade(Style s, RGB under, bool web) const {
    if (!tinted() || opt("twilight", "where") == (web ? "terminal" : "web")) return s;  // where: which screens are tinted
    auto mul = [&](RGB v) { return v < 0 ? v : (int)lround((v >> 16 & 255) * tint[0]) << 16 | (int)lround((v >> 8 & 255) * tint[1]) << 8 | (int)lround((v & 255) * tint[2]); };
    auto ratio = [](RGB a, RGB b) {
        auto lum = [](RGB v) { double o = 0; int sh = 16; for (double w : {0.2126, 0.7152, 0.0722}) { double x = (v >> sh & 255) / 255.0; o += w * (x <= 0.03928 ? x / 12.92 : pow((x + 0.055) / 1.055, 2.4)), sh -= 8; } return o + 0.05; };
        double x = lum(a), y = lum(b);
        return x > y ? x / y : y / x;
    };
    RGB bg0 = s.bg >= 0 ? s.bg : under, f = mul(s.fg), b = mul(bg0);
    if (s.fg >= 0 && bg0 >= 0) {  // as readable as the theme made it, up to 4.5:1
        double need = std::min(ratio(s.fg, bg0), 4.5);
        RGB end = ratio(0, b) > ratio(0xffffff, b) ? 0 : 0xffffff, o = f;
        for (double k = 0.1; ratio(o, b) < need && k <= 1.01; k += 0.1) {
            o = 0;
            for (int sh : {16, 8, 0}) o |= std::clamp((int)lround((f >> sh & 255) + ((end >> sh & 255) - (f >> sh & 255)) * k), 0, 255) << sh;
        }
        f = o;
    }
    s.fg = f, s.bg = mul(s.bg);
    return s;
}
std::string Core::twilight_cmd(std::string a) {  // what to say, "!" first: an error
    std::string w = word(a);
    long v = atol((w == "off" ? a : w).c_str());
    if (w == "preview") { tw_preview = now_ms() + 6000; return "Day to night and back"; }
    if (w == "off") { tw_off = now_ms() + std::clamp(v ? v : 60, 1L, 1440L) * 60000, tw_hold = 0; return "No tint for " + std::to_string(std::clamp(v ? v : 60, 1L, 1440L)) + " minutes: /twilight auto ends it"; }
    if (w == "auto") { tw_off = tw_hold = 0; return "Back to " + opt("twilight", "mode"); }
    if (v >= 1000 && v <= 6500) { tw_hold = v, tw_off = 0; return std::to_string(v) + " K until /twilight auto"; }
    if (!w.empty()) return "!Usage: /twilight [preview | off [minutes] | auto | 1000..6500]";
    double lat, lon;
    std::string mode = opt("twilight", "mode");
    if (!on("twilight", "enabled")) return "Twilight is off: /set twilight.enabled on, and where you are: /set twilight.location 52.52,13.40";
    bool sun = mode == "sun" && parse_place(opt("twilight", "location"), lat, lon);
    return "Twilight: " + std::to_string((int)lround(night(time(nullptr)) * 100)) + "% night, " + (mode == "always" ? "always" : sun ? "the sun at " + opt("twilight", "location") : "from " + opt("twilight", "start") + " to " + opt("twilight", "end") + (mode == "sun" ? " (set location to follow the sun)" : ""));
}

// ---- screensaver ------------------------------------------------------------------
static int rnd(int a, int b) { return a + rand() % std::max(1, b - a + 1); }
static float rndf() { return rand() / (float)RAND_MAX; }
static RGB dim_to(RGB c, float k) { return (int)((c >> 16 & 255) * k) << 16 | (int)((c >> 8 & 255) * k) << 8 | (int)((c & 255) * k); }

void Saver::frame(const std::string& k, int W, int H, long long now, std::vector<Cell>& g) {
    bool fresh = k != kind || W != w || H != h;
    if (fresh) kind = k, w = W, h = H, p.clear(), next = now + 8000, at = now;
    float dt = std::min(0.3f, (now - at) / 1000.0f), t = now % 100000000 / 1000.0f;
    at = now;
    g.assign((size_t)w * h, {' ', {-1, 0, 0}});
    auto put = [&](float x, float y, uint32_t ch, RGB c) { int X = (int)floorf(x), Y = (int)floorf(y); if (X >= 0 && X < w && Y >= 0 && Y < h) g[Y * w + X] = {ch, {c, 0, 0}}; };
    if (kind == "matrix") {  // a drop per column: a bright head, a trail fading to dark green
        auto drop = [&](P& d) { d.y = (float)-rnd(0, h * 2), d.vy = (float)rnd(8, 24), d.n = rnd(4, std::max(5, h / 2)); };
        auto glyph = [] { int i = rnd(0, 65); return i < 56 ? 0xFF66u + i : (uint32_t)'0' + (i - 56); };
        if (fresh) { p.resize(w), glyphs.resize((size_t)w * h); for (auto& d : p) drop(d); for (auto& c : glyphs) c = glyph(); }
        for (int x = 0; x < w; x++) {
            P& d = p[x];
            if ((d.y += d.vy * dt) - d.n > h) drop(d);
            for (int i = 0; i <= d.n; i++) {
                int y = (int)floorf(d.y) - i;
                if (y < 0 || y >= h) continue;
                uint32_t& c = glyphs[(size_t)y * w + x];
                if (rnd(0, 49) == 0) c = glyph();
                put(x, y, c, i ? dim_to(0x00FF46, powf(1 - std::min(4, i * 5 / (d.n + 1)) / 5.0f, 1.5f) * 0.9f + 0.1f) : 0xD8FFD8);
            }
        }
    } else if (kind == "particles") {  // soft motes drifting and pulsing
        static const RGB HUES[] = {0x5CE1E6, 0xB388FF, 0xFF80BF, 0xFFD166, 0x7CF5B0};
        if (fresh) for (int i = std::clamp(w * h / 60, 20, 160); i--;) { float a = rndf() * 6.283f; p.push_back({rndf() * w, rndf() * h, cosf(a) * (0.5f + rndf() * 2), sinf(a) * (0.25f + rndf()), rndf() * 6.3f, 0.6f + rndf() * 1.4f, rnd(0, 4)}); }
        auto wrap = [](float v, int m) { return v - m * floorf(v / m); };
        for (auto& m : p) {
            m.x = wrap(m.x + (m.vx + sinf(t * 0.4f + m.ph) * 0.6f) * dt, w), m.y = wrap(m.y + (m.vy + cosf(t * 0.3f + m.ph) * 0.3f) * dt, h);
            float k = roundf(8 * (0.55f + 0.45f * sinf(t * m.sp + m.ph))) / 8;  // in steps: fewer cells change a frame
            put(wrap(m.x - m.vx * 0.6f, w), wrap(m.y - m.vy * 0.6f, h), 0xB7, dim_to(HUES[m.n], k * 0.35f));
            put(m.x, m.y, k > 0.75f ? 0x2022 : k > 0.4f ? 0x2219 : 0xB7, dim_to(HUES[m.n], k));
        }
    } else {  // stars: three layers drifting left, and now and then a shooting star
        static const struct { float n, speed; RGB c; uint32_t ch[2]; } LAYER[] = {{1 / 45.f, 0.25f, 0x56607E, {'.', 0xB7}}, {1 / 110.f, 0.7f, 0xA4AECB, {0xB7, '+'}}, {1 / 300.f, 1.5f, 0xEEF1FF, {'*', 0x2726}}};
        if (fresh) for (int l = 0; l < 3; l++) for (int i = std::max(3, (int)(w * h * LAYER[l].n)); i--;) p.push_back({rndf() * w, (float)rnd(0, h - 1), 0, 0, rndf() * 6.3f, (float)rnd(0, 1), l});
        for (auto& s : p) {
            auto& l = LAYER[s.n];
            if ((s.x -= l.speed * dt) < 0) s.x += w, s.y = (float)rnd(0, h - 1);
            put(s.x, s.y, l.ch[(int)s.sp], dim_to(l.c, 0.7f + roundf(3 * sinf(t * 1.3f + s.ph)) / 10));
        }
        if (now >= next && next) meteor = {(float)rnd(w / 4, w - 1), (float)rnd(0, h / 3), -(w / 2 + rndf() * w / 3), h / 4 + rndf() * h / 6, 0, 0, 0}, next = 0;
        if (!next) {
            meteor.x += meteor.vx * dt, meteor.y += meteor.vy * dt;
            for (int i = 0; i < 8; i++) put(meteor.x - meteor.vx * i * 0.015f, meteor.y - meteor.vy * i * 0.015f, i ? 0xB7 : '*', dim_to(0xFFF4D6, 1 - i / 8.f));
            if (meteor.x < -8 || meteor.y > h + 4) next = now + 8000 + rnd(0, 14000);
        }
    }
}
bool Core::saver_start(std::string k) {
    static const char* ALL[] = {"matrix", "particles", "stars"};
    if (!attached()) return false;
    if (k == "random" || k.empty()) do k = ALL[rnd(0, 2)]; while (k == last_saver);
    saver = last_saver = k, web_full = true, ver++;
    if (cast) cast("{\"t\":\"ss\",\"on\":true}");
    return true;
}
static void saver_web(Core& c) {  // the frame's changed cells to the browsers, at the size the last one asked for
    if (c.saver.empty() || !c.cast || !c.web_w) return;
    std::vector<Cell> g;
    c.web_saver.frame(c.saver, c.web_w, c.web_h, c.now_ms(), g);
    if (c.web_full || c.web_shown.size() != g.size()) c.web_shown.assign(g.size(), {' ', {-1, 0, 0}}), c.web_full = true;
    std::string o = "{\"t\":\"ssf\",\"w\":" + std::to_string(c.web_w) + ",\"h\":" + std::to_string(c.web_h) + ",\"full\":" + (c.web_full ? "true" : "false") + ",\"c\":[";
    size_t none = o.size();
    for (int y = 0; y < c.web_h; y++)
        for (int x = 0; x < c.web_w;) {
            size_t i = (size_t)y * c.web_w + x;
            if (g[i] == c.web_shown[i]) { x++; continue; }
            RGB fg = g[i].st.fg;
            int x0 = x;
            std::string t;
            for (; x < c.web_w && g[y * c.web_w + x].st.fg == fg && !(g[y * c.web_w + x] == c.web_shown[y * c.web_w + x]); x++) utf8_put(t, g[y * c.web_w + x].ch);
            o += std::string(o.size() == none ? "" : ",") + "[" + std::to_string(y) + "," + std::to_string(x0) + "," + json_str(t) + "," + std::to_string(fg < 0 ? fg : c.shade({fg, 0, 0}, 0).fg) + "]";
        }
    if (o.size() > none || c.web_full) c.cast(o + "]}");
    c.web_full = false, c.web_shown.swap(g);
}

// ---- preview: a card under links -------------------------------------------------------
bool public_ip(uint32_t a) {  // an IPv4 address (host order) out on the internet: never the LAN, the board or a special range
    auto in = [&](uint32_t net, int bits) { return a >> (32 - bits) == net >> (32 - bits); };
    return !(in(0x00000000, 8) || in(0x0A000000, 8) || in(0x64400000, 10) || in(0x7F000000, 8) || in(0xA9FE0000, 16) || in(0xAC100000, 12) || in(0xC0000000, 24) || in(0xC0000200, 24) ||
             in(0xC0A80000, 16) || in(0xC6120000, 15) || in(0xC6336400, 24) || in(0xCB007100, 24) || in(0xE0000000, 3));
}
static std::string lower(std::string s) { for (auto& c : s) c = (char)tolower((unsigned char)c); return s; }
static bool starts(const std::string& s, const char* p) { return s.rfind(p, 0) == 0; }
std::string url_host(const std::string& u) {  // of an https:// one, "" if there's anything odd about it (a login, a port)
    if (!starts(u, "https://")) return "";
    std::string h = lower(u.substr(8, u.find_first_of("/?#\\", 8) - 8));
    bool ok = !h.empty() && h.size() < 254 && std::all_of(h.begin(), h.end(), [](unsigned char c) { return isalnum(c) || c == '.' || c == '-'; });
    return ok ? h : "";
}
std::string url_join(const std::string& base, const std::string& u) {  // u as a link on that page; https only, else ""
    if (u.empty() || u.size() > 2000 || std::any_of(u.begin(), u.end(), [](unsigned char c) { return c <= ' ' || c == 0x7f || c == '"' || c == '<'; })) return "";
    std::string o = u, l = lower(u.substr(0, 8)), site = base.substr(0, base.find_first_of("/?#", 8));
    if (starts(l, "https://")) o = "https://" + u.substr(8);
    else if (starts(u, "//")) o = "https:" + u;
    else if (u[0] == '/') o = site + u;
    else if (u.find(':') < u.find_first_of("/?#")) return "";
    else { std::string p = base.substr(0, base.find_first_of("?#")); size_t s = p.rfind('/'); o = (s > 7 && s != std::string::npos ? p.substr(0, s) : site) + "/" + u; }
    return url_host(o).empty() ? "" : o;
}
static std::vector<std::string> links(const std::string& text) {
    std::string plain;
    mirc_walk(text, {}, [&](uint32_t c, const Style&) { utf8_put(plain, c); });
    std::vector<std::string> out;
    for (auto w : split(plain, ' ')) {
        w.erase(0, w.find_first_not_of("([<'\"`"));
        w = w.substr(0, w.find_first_of("<>\""));
        std::string l = lower(w.substr(0, 8));
        if (starts(l, "http://")) w = "https://" + w.substr(7);
        else if (starts(l, "https://")) w = "https://" + w.substr(8);
        else if (starts(l, "www.")) w = "https://" + w;
        else continue;
        while (!w.empty() && strchr(".,;:!?'*", w.back())) w.pop_back();
        if (!w.empty() && w.back() == ')' && w.find('(') == std::string::npos) w.pop_back();
        if (!w.empty() && w.back() == ']' && w.find('[') == std::string::npos) w.pop_back();
        if (w.size() <= 1000 && url_host(w).find('.') != std::string::npos && std::find(out.begin(), out.end(), w) == out.end()) out.push_back(w);
    }
    return out;
}
static std::string tidy(const std::string& s, size_t max) {  // one line of text out of HTML, cut at max characters
    static const std::map<std::string, const char*> ENT = {{"amp", "&"}, {"lt", "<"}, {"gt", ">"}, {"quot", "\""}, {"apos", "'"}, {"nbsp", " "}, {"ndash", "–"}, {"mdash", "—"}, {"hellip", "…"},
                                                           {"lsquo", "‘"}, {"rsquo", "’"}, {"ldquo", "“"}, {"rdquo", "”"}, {"middot", "·"}, {"copy", "©"}, {"reg", "®"}, {"trade", "™"}};
    std::string d, o;
    for (size_t i = 0; i < s.size(); i++) {
        size_t e = s[i] == '&' ? s.find(';', i) : std::string::npos;
        if (e == std::string::npos || e - i > 10) { d += s[i]; continue; }
        std::string n = s.substr(i + 1, e - i - 1);
        if (n[0] == '#') { uint32_t cp = n.size() > 1 && (n[1] | 32) == 'x' ? strtoul(n.c_str() + 2, nullptr, 16) : strtoul(n.c_str() + 1, nullptr, 10); if (cp && cp < 0x110000 && (cp < 0xd800 || cp > 0xdfff)) utf8_put(d, cp); }
        else if (auto it = ENT.find(n); it != ENT.end()) d += it->second;
        else { d += s[i]; continue; }
        i = e;
    }
    size_t n = 0;
    bool gap = false;
    for (size_t i = 0; i < d.size();) {
        uint32_t c = utf8_next(d, i);
        if (c <= 0x20 || (c >= 0x7f && c <= 0xa0)) { gap = !o.empty(); continue; }
        if (n + gap >= max) return o + "…";
        if (gap) o += ' ', n++, gap = false;
        utf8_put(o, c), n++;
    }
    return o;
}
static std::string attr(const std::string& tag, const std::string& low, const char* name) {  // low: tag in lower case
    for (size_t at = low.find(name); at != std::string::npos; at = low.find(name, at + 1)) {
        size_t i = at + strlen(name);
        if (!at || !(isspace((unsigned char)low[at - 1]) || low[at - 1] == '/' || low[at - 1] == '"' || low[at - 1] == '\'')) continue;
        while (i < tag.size() && isspace((unsigned char)tag[i])) i++;
        if (i >= tag.size() || tag[i++] != '=') continue;
        while (i < tag.size() && isspace((unsigned char)tag[i])) i++;
        if (i >= tag.size()) return "";
        char q = tag[i] == '"' || tag[i] == '\'' ? tag[i++] : 0;
        return tag.substr(i, (q ? tag.find(q, i) : tag.find_first_of(" \t\r\n>", i)) - i);
    }
    return "";
}

void Core::preview(Buffer* b, Line& l) {  // before the line goes to the screens
    int n = 0, max = std::clamp(atoi(opt("preview", "max").c_str()), 0, 10);
    std::vector<std::string> skip = split(lower(opt("preview", "ignore")), ' ');
    for (auto& u : links(l.text)) {
        if (n++ >= max) break;  // a message
        std::string h = url_host(u), path = lower(u.substr(0, u.find_first_of("?#"))), x;
        bool ign = false;  // a domain of the ignore list, or a sub-domain of one
        for (auto& d : skip) ign |= !d.empty() && (h == d || (h.size() > d.size() && h.compare(h.size() - d.size() - 1, d.size() + 1, "." + d) == 0));
        if (ign) continue;
        if (size_t s = path.rfind('/'), d = path.rfind('.'); s > 7 && d != std::string::npos && d > s) x = " " + path.substr(d + 1) + " ";
        const char* k = x.empty() ? "" : strstr(" png jpg jpeg gif webp avif bmp svg ", x.c_str()) ? "image" : strstr(" mp3 ogg oga opus wav m4a aac flac ", x.c_str()) ? "audio" : strstr(" mp4 webm m4v ogv mov ", x.c_str()) ? "video" : "";
        if (*k && !on("preview", k[0] == 'i' ? "images" : "media")) continue;
        if (*k) { l.em += std::string(l.em.empty() ? "" : ",") + "{\"type\":\"" + k + "\",\"url\":" + json_str(u) + "}"; continue; }
        if (!on("preview", "links")) continue;
        std::string ask = u;
        if (h == "youtu.be" || h == "youtube.com" || (h.size() > 12 && h.compare(h.size() - 12, 12, ".youtube.com") == 0)) {  // its page is huge, this says the same
            ask = "https://www.youtube.com/oembed?format=json&url=";
            char e[4];
            for (unsigned char c : u) snprintf(e, sizeof e, "%%%02X", c), ask += e;
        }
        if (fetch) fetch({b->id, l.id, ask, u, 0, "", "", ""});
    }
}
void Core::fetched(const Fetch& f) {
    if (f.status != 200) return;
    Buffer* b = by_id(f.buf);
    Line* l = nullptr;
    if (b) for (auto it = b->lines.rbegin(); it != b->lines.rend() && !l; ++it) if (it->id == f.id) l = &*it;
    if (!l) return;  // gone meanwhile
    std::string title, desc, site, image, em;
    if (starts(f.type, "image/") || starts(f.type, "audio/") || starts(f.type, "video/")) {
        if (!on("preview", starts(f.type, "image/") ? "images" : "media")) return;
        em = "{\"type\":\"" + f.type.substr(0, 5) + "\",\"url\":" + json_str(f.show) + "}";
    } else {
        if (f.type == "application/json") {
            auto j = json_flat(f.body);
            title = j["title"], desc = j["author_name"], site = j["provider_name"], image = j["thumbnail_url"];
        } else if (f.type.empty() || starts(f.type, "text/html") || starts(f.type, "application/xhtml")) {
            std::string low = lower(f.body);
            std::map<std::string, std::string> m;
            size_t end = std::min(low.find("</head"), low.size());
            for (size_t at = low.find("<meta"); at < end; at = low.find("<meta", at + 5)) {
                size_t e = at;  // its '>', one in quotes isn't
                for (char q = 0; e < end && (q || low[e] != '>'); e++) if (q ? low[e] == q : low[e] == '"' || low[e] == '\'') q = q ? 0 : low[e];
                std::string t = f.body.substr(at, e - at), tl = low.substr(at, e - at), k = attr(t, tl, "property");
                if (k.empty()) k = attr(t, tl, "name");
                m.emplace(lower(k), attr(t, tl, "content"));
            }
            auto any = [&](std::initializer_list<const char*> ks) { for (auto k : ks) if (auto i = m.find(k); i != m.end() && !i->second.empty()) return i->second; return std::string(); };
            title = any({"og:title", "twitter:title"});
            if (size_t t = low.find("<title"); title.empty() && t < end)
                if (size_t s = low.find('>', t), e = low.find("</title", t); e != std::string::npos && s < e) title = f.body.substr(s + 1, e - s - 1);
            desc = any({"og:description", "twitter:description", "description"}), site = any({"og:site_name"}), image = any({"og:image:secure_url", "og:image", "twitter:image"});
        }
        title = tidy(title, 160), desc = tidy(desc, 240), site = tidy(site, 60), image = on("preview", "images") ? url_join(f.url, tidy(image, 2000)) : "";
        if (title.empty()) return;
        if (site.empty()) site = url_host(f.show), site = starts(site, "www.") ? site.substr(4) : site;
        if (desc == title) desc.clear();
        em = "{\"type\":\"link\",\"url\":" + json_str(f.show) + ",\"title\":" + json_str(title) + ",\"site\":" + json_str(site);
        if (!desc.empty()) em += ",\"desc\":" + json_str(desc);
        if (!image.empty()) em += ",\"image\":" + json_str(image);
        em += "}";
        if (on("preview", "terminal")) l->cards.push_back(site + " · " + title + (desc.empty() ? "" : " — " + desc));
    }
    l->em += (l->em.empty() ? "" : ",") + em, ver++;
    if (cast) cast("{\"t\":\"embed\",\"buf\":" + std::to_string(b->id) + ",\"id\":" + std::to_string(l->id) + ",\"em\":[" + l->em + "]}");
}

void Core::extras() {
    saver_web(*this);
    long long now = now_ms();
    if (now - extra_at < 1000) return;
    extra_at = now;
    autoaway(*this), twilight(*this), log_flush(), chan_timers(), plug_tick();
    for (Buffer* x : {active, split_buf})  // no_implicit_names: the channel on screen loads its list once per join
        if (x && x->srv && x->type == BT::CHANNEL && x->joined && !x->names_got && x->srv->state == SS::CONNECTED && x->srv->names_off()) x->names_got = true, send(x->srv, "NAMES " + x->name);
    if (time_t t = time(nullptr); !clock_ok && t > 1700000000) {  // the time came: lines from before it get theirs
        long long shift = (long long)t - now / 1000 - clock_base;
        clock_ok = true, prune_at = 0;  // log_keep can tell old files now
        for (auto& b : bufs) {
            for (auto& l : b->lines) if (l.ts < 1700000000) l.ts += shift;
            if (cast) cast(web_lines(b.get(), "lines", 0, b->lines.size()));
        }
        ver++;
    } else if (!clock_ok) clock_base = (long long)t - now / 1000;
    long idle = on("screensaver", "enabled") ? atol(opt("screensaver", "idle").c_str()) * 60000 : 0;
    if (!attached()) moved_at = now, saver.clear();
    else if (idle && saver.empty() && now - moved_at >= idle) saver_start(opt("screensaver", "saver"));
}

// ---- the time zone ------------------------------------------------------------------
std::string tz_rule(const std::string& zone) {
    std::string z = trim(zone);
    for (auto& c : z) if (c == ' ') c = '_';
    if (z.empty() || z.size() > 60) return "";
    auto low = [](std::string s) { for (auto& c : s) c = (char)tolower((unsigned char)c); return s; };
    std::string want = low(z);
    for (const char* p = ZONES; *p;) {  // "Name RULE\n"
        const char *sp = strchr(p, ' '), *nl = strchr(sp, '\n');
        std::string n = low(std::string(p, sp));
        if (n == want || n.substr(n.rfind('/') + 1) == want) return std::string(sp + 1, nl);
        p = nl + 1;
    }
    // a POSIX rule: a name (3+ letters or <...>), then an offset
    size_t i = 0;
    if (z[0] == '<') i = z.find('>') == std::string::npos ? 0 : z.find('>') + 1;
    else while (i < z.size() && isalpha((unsigned char)z[i])) i++;
    bool name = z[0] == '<' ? i > 2 : i >= 3;
    return name && i < z.size() && (isdigit((unsigned char)z[i]) || ((z[i] == '-' || z[i] == '+') && i + 1 < z.size() && isdigit((unsigned char)z[i + 1]))) &&
                   z.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789<>+-,./:") == std::string::npos ? z : "";
}

// ---- /plugin: the four, as iSekur's plugin window shows them ----------------------------------
const std::vector<Plugin> PLUGINS = [] {  // A to Z, wherever a list shows them (the webchat window, /plugin, the console window)
    std::vector<Plugin> v = {
    {"autoaway", "Away when nobody is attached (no terminal, no webchat) or after a while without a key; back when you send a message or command. A /away of yours is left alone."},
    {"preview", "A card under links people post: title, description and picture in the webchat, a line of text in the terminal. The board fetches the pages (https only, never your network)."},
    {"screensaver", "After a while without a key or the mouse, the terminal and the webchat show digital rain, floating particles or drifting stars until you touch something."},
    {"twilight", "Warms the colors after dark, like Night Shift, in the terminal and the webchat. Night is sunset to sunrise where you are, worked out on the board, or the hours you pick."},
    {"autosort", "Keeps the tabs in order: each network's together, its console first, then channels and chats A to Z. A tab you /move stays where you put it."},
    {"awaylog", "While you're away (or nothing is attached) it keeps your highlights and private messages; when you're back, a summary in each network's console. /awaylog shows it again."},
    {"keepnick", "Takes your nick back when it's free: while you're on another one it asks the server every `every` seconds, and right away when its holder quits or renames. A /nick of yours stops it on that network."},
    {"seen", "/seen nick says when and where a nick was last seen: talking, joining, leaving, quitting, renaming. With `reply` on, !seen nick in a channel gets an answer too. Kept until a restart."},
    {"remind", "/remind 10m check the build, /remind 1h30m ..., /remind 18:30 call home: shown in the tab you set it in and the one you're on. Saved: one that came due while the board was off shows when it starts."},
    {"pmguard", "Private messages from people you haven't let through are held, not opened in a tab. /pmguard allow nick opens it. People you /msg or /query are let through, and so are services and notices."},
    {"pasteguard", "A paste of several lines into a channel or a query goes to a pastebin (paste.rs) and only its link is said. If the upload fails, nothing is sent: /pasteguard send or retry."},
    {"push", "Your highlights and private messages to your phone while you're away or nothing is attached: ntfy (no account) or a Telegram bot. /push test checks it."},
    {"eventshidemgr", "Runs of joins, parts, quits and other events folded into one row, \"3 joined, 2 left\", in the terminal (Alt+E opens them) and the webchat (a click). Logs keep every line."},
    {"dropzone", "Drop a file on the webchat (or paste a screenshot) and it goes to a file host: litterbox (the link lasts `expire`), else uguu. The link shows in your tab to copy, or is said there (action send). Up to 5 MB; whoever has the link can open the file."},
    };
    std::sort(v.begin(), v.end(), [](const Plugin& a, const Plugin& b) { return strcmp(a.name, b.name) < 0; });
    return v;
}();
static const Plugin* plugin(const std::string& n) {
    for (auto& p : PLUGINS) if (n == p.name) return &p;
    return nullptr;
}

Panel Core::panel(const std::string& n) {
    Panel p;
    time_t t = time(nullptr);
    if (n == "twilight") {
        p.lines.push_back(!clock_ok ? "Waiting for the time (general.ntp_server)" : !on("twilight", "enabled") ? "Off" : twilight_cmd(""));
        if (clock_ok) p.lines.push_back("Here it is " + fmt_time(t, "%H:%M") + " (" + opt("general", "timezone") + (opt("general", "timezone") == "UTC" ? ": /set timezone Europe/Berlin for yours)" : ")"));
        p.sky = on("twilight", "enabled") ? std::round(night(t) * 100) / 100 : 0;
        p.actions = {{"Preview", "preview"}, {"Off for an hour", "off"}, {"Auto", "auto"}};
    } else if (n == "screensaver") p.actions = {{"Try it", ""}};
    else if (n == "autoaway") {
        std::string away;
        for (auto& s : servers) if (s->auto_away) away += " " + net_label(s.get());
        if (!away.empty()) p.lines.push_back("Away now on" + away);
    } else plug_panel(n, p);
    return p;
}

void Core::plugin_cmd(Buffer* b, std::string args) {  // what it says goes to the console tab: the plugin window reads it there
    b = home;
    auto err = [&](const std::string& e) { print(b, LK::ERROR, e); };
    std::string w = word(args), n = word(args);
    if (w.empty() || w == "list") {
        for (auto& p : PLUGINS) print(b, LK::INFO, std::string(on(p.name, "enabled") ? "\x02on \x02 " : "off ") + p.name + ": " + p.desc);
        return print(b, LK::INFO, "/plugin enable|disable name, /plugin set name key value; in the terminal and the webchat /plugin opens their window");
    }
    if (plugin(w)) {  // /plugin twilight preview: its panel's buttons
        std::string a = trim(n + " " + args);
        if (w == "twilight") return command(b, "twilight", a);
        if (w == "screensaver") return command(b, "screensaver", a);
        for (const char* c : {"awaylog", "seen", "remind", "pmguard", "pasteguard", "push"}) if (w == c) return command(b, w, a);
        return err("Nothing to run in " + w);
    }
    if (w == "enable" || w == "disable") {
        if (!plugin(n)) return err("No plugin " + n + " here: /plugin lists them");
        return set(b, n + ".enabled " + (w == "enable" ? "on" : "off"));
    }
    if (w == "set") {
        std::string k = word(args);
        if (!plugin(n) || k.empty()) return err("Usage: /plugin set name key [value]");
        return set(b, n + "." + k + " " + (trim(args).empty() ? "\"\"" : args));
    }
    if (w == "install" || w == "remove" || w == "update" || w == "reload" || w == "refresh" || w == "available") return err("They are built in: nothing to " + w + " on the ESP32");
    err("Usage: /plugin [name [args]] | enable|disable name | set name key [value]");
}

static bool has_cmd(const std::string& n) {  // the plugins with a command of their own
    for (const char* c : {"twilight", "screensaver", "awaylog", "seen", "remind", "pmguard", "pasteguard", "push"}) if (n == c) return true;
    return false;
}
std::string Core::plugins_json(Buffer*) {
    auto arr = [](const std::vector<std::string>& v) { std::string o = "["; for (auto& x : v) o += (o.size() > 1 ? "," : "") + json_str(x); return o + "]"; };
    Buffer* con = home;
    std::string o = "{\"t\":\"plugins\",\"fetching\":0,\"have\":1,\"err\":\"\",\"age\":-1,\"scopes\":[\"\"],\"added\":" + std::to_string(con->added) +
                    ",\"last\":" + json_str(con->lines.empty() ? "" : con->lines.back().text) + ",\"lasterr\":" + (!con->lines.empty() && con->lines.back().kind == LK::ERROR ? "1" : "0") + ",\"installed\":[";
    for (auto& p : PLUGINS) {
        bool onn = on(p.name, "enabled");
        o += std::string(o.back() == '[' ? "" : ",") + "{\"name\":\"" + p.name + "\",\"state\":\"" + (onn ? "on" : "off") + "\",\"version\":\"\",\"local\":\"\",\"desc\":" + json_str(p.desc) +
             ",\"author\":\"Gerardo Canosa\",\"contact\":\"https://github.com/gcanosa/iSekur\",\"official\":1,\"cat\":1,\"update\":0,\"edited\":0,\"on\":" + (onn ? "[\"\"]" : "[]") + ",\"cmds\":" +
             (has_cmd(p.name) ? "[\"" + std::string(p.name) + "\"]" : "[]") + ",\"sets\":[";
        std::string cfgj;
        for (auto& k : KEYS) {
            if (p.name != std::string(k.sec)) continue;
            auto s = cfg.find(k.sec);
            if (s != cfg.end()) if (auto v = s->second.find(k.key); v != s->second.end() && !v->second.empty()) cfgj += std::string(cfgj.empty() ? "" : ",") + json_str(k.key) + ":" + json_str(v->second);
            if (std::string(k.key) == "enabled") continue;  // the window has its own row
            o += std::string(o.back() == '[' ? "" : ",") + "{\"key\":\"" + k.key + "\",\"def\":" + json_str(k.def) + ",\"scope\":\"g\",\"flag\":0,\"help\":" + json_str(k.help) +
                 ",\"choices\":" + arr(k.choices ? split(k.choices, ' ') : std::vector<std::string>{}) + ",\"secret\":0}";
        }
        Panel pn = panel(p.name);
        o += "],\"panel\":";
        if (pn.lines.empty() && pn.actions.empty()) o += "null";
        else {
            char sky[16];
            snprintf(sky, sizeof sky, "%.2f", pn.sky);
            o += "{\"lines\":" + arr(pn.lines) + ",\"sky\":" + sky + ",\"actions\":[";
            for (auto& [l, a] : pn.actions) o += std::string(o.back() == '[' ? "" : ",") + "[" + json_str(l) + "," + json_str(trim("/plugin " + std::string(p.name) + " " + a)) + "]";
            o += "]}";
        }
        o += ",\"cfg\":{\"\":{" + cfgj + "}}}";
    }
    return o + "],\"catalog\":[]}";
}

// ---- eventshidemgr --------------------------------------------------------------------
int fold_kind(const Line& l) {
    if (l.self) return -1;  // yours end a run
    const std::string& t = l.text;
    switch (l.kind) {
    case LK::JOIN: return 0;
    case LK::QUIT: return 1;
    case LK::PART: return t.find(" was kicked by ") != std::string::npos ? 5 : 1;
    case LK::NICK: return 2;
    case LK::HOST: return 3;
    case LK::MODE: return t.rfind("mode/", 0) == 0 ? 4 : -1;
    case LK::TOPIC: return t.find(" changed the topic to: ") != std::string::npos || t.find(" removed the topic") != std::string::npos ? 6 : -1;
    default: return -1;
    }
}
int Core::fold_flags() const {
    if (!on("eventshidemgr", "enabled")) return 0;
    int f = 1 | (on("eventshidemgr", "names") ? 2 : 0);
    static const std::pair<const char*, int> KIND[] = {{"joins", 0}, {"leaves", 1}, {"nicks", 2}, {"hosts", 3}, {"modes", 4}, {"kicks", 5}, {"topics", 6}};
    for (auto [k, n] : KIND) if (on("eventshidemgr", k)) f |= 16 << n;
    return f;
}

// ---- dropzone -------------------------------------------------------------------------
static const size_t DROP_MAX = 5 << 20;  // ponytail: the file waits in PSRAM; streaming it on would allow more
std::string Core::drop_check(int buf, size_t size) {
    Buffer* b = by_id(buf);
    if (!on("dropzone", "enabled")) return "dropzone is off: /plugin enable dropzone";
    if (!b || !b->srv || b->type == BT::STATUS) return "Drop it on a channel or a private chat";
    if (!upload) return "No uploads here";
    if (uploading) return "One file at a time: the last one is still going";
    if (!size) return "The file is empty";
    if (size > DROP_MAX) return "Up to 5 MB on the ESP32";
    return "";
}
void Core::drop_take(int buf, const std::string& name, std::string&& data) {
    Buffer* b = by_id(buf);
    if (!b || !drop_check(buf, data.size()).empty()) return;
    std::string n;
    for (unsigned char c : name) if (c >= 0x20 && c != '"' && c != '\\' && c != 0x7f && n.size() < 100) n += (char)c;  // it goes in a form header
    if (n.empty()) n = "pasted";
    uploading = true;
    char kb[32];
    snprintf(kb, sizeof kb, "%.1f KB", data.size() / 1024.0);
    print(b, LK::INFO, "Sending " + n + " (" + kb + ") to " + split(opt("dropzone", "service"), ' ')[0] + "...");
    upload({buf, n, std::move(data), opt("dropzone", "service"), opt("dropzone", "expire"), opt("dropzone", "field")});
}
void Core::uploaded(const Upload& u) {
    uploading = false;
    Buffer* b = by_id(u.buf);
    if (!b) return;
    if (u.url.empty()) return print(b, LK::ERROR, u.name + " didn't go: " + u.err);
    if (opt("dropzone", "action") == "send" && b->srv && b->srv->state == SS::CONNECTED) return say(b, u.url, LK::MSG);
    print(b, LK::INFO, u.name + ": " + u.url + " (" + u.host + (u.host == "litterbox" ? ", for " + opt("dropzone", "expire") : "") + "). Only you see this line: copy the link to share it");
}
