// iSekur lite: the state every screen shares (SSH terminal, webchat, USB console). No ESP-IDF in here: test/ builds it on a PC.
#pragma once
#include <cstdint>
#include <ctime>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#define ISEKUR_VERSION "0.1.0-esp32"

// ---- text.cpp: lifted from iSekur ------------------------------------------
using Ini = std::map<std::string, std::map<std::string, std::string>>;
using RGB = int32_t;  // 0xRRGGBB, -1 = terminal default
enum { A_BOLD = 1, A_ITALIC = 2, A_UNDER = 4, A_REV = 8, A_DIM = 16 };
struct Style { RGB fg = -1, bg = -1; int attr = 0; bool operator==(const Style& o) const { return fg == o.fg && bg == o.bg && attr == o.attr; } };
struct Theme {
    std::string name;
    std::map<std::string, Style> el;
    std::vector<RGB> nicks;
    std::map<std::string, std::string> layout;
    Style get(const std::string& k, const char* other = "default") const;
    std::string lay(const std::string& k, const std::string& def) const;
};
struct Msg {
    std::map<std::string, std::string> tags;
    std::string prefix, nick, cmd;
    std::vector<std::string> params;
    const std::string& p(size_t i) const;  // "" if missing
    const std::string& last() const { return p(params.empty() ? 0 : params.size() - 1); }
};
std::string trim(const std::string& s);
std::vector<std::string> split(const std::string& s, char sep);
std::string word(std::string& rest);  // takes the first word ("in quotes" too) off rest
Ini ini_parse(std::string_view text, bool comments);
std::string ini_write(const Ini& ini);
RGB parse_color(const std::string& s);
std::string rgb_hex(RGB c);
extern std::string_view themes_blob;  // every theme file, each after a "%%name" line
std::vector<std::string> theme_names();
bool load_theme(const std::string& name, Theme& out);
RGB nick_rgb(const Theme& t, const std::string& nick);
uint32_t utf8_next(const std::string& s, size_t& i);
void utf8_put(std::string& out, uint32_t cp);
int cp_width(uint32_t cp);
void mirc_walk(const std::string& s, Style base, const std::function<void(uint32_t, const Style&)>& f);
std::string json_str(const std::string& s);
std::map<std::string, std::string> json_flat(const std::string& s);
bool irc_parse(const std::string& line, Msg& m);
std::string irc_lower(const std::string& s);
std::string b64(const std::string& s);
std::string fmt_time(time_t t, const std::string& fmt);
time_t parse_server_time(const std::string& iso);

// ---- core.cpp --------------------------------------------------------------
enum class LK { MSG, ACTION, NOTICE, JOIN, PART, QUIT, NICK, MODE, TOPIC, INFO, ERROR };
struct Line { time_t ts; LK kind; std::string nick, text; bool self = false, hilight = false; };
enum class BT { STATUS, CHANNEL, QUERY };
enum class SS { DISCONNECTED, CONNECTING, REGISTERING, CONNECTED };
struct Nick { std::string nick, prefix; bool away = false; };
struct Server;
struct Buffer {
    int id;
    BT type;
    std::string name;
    Server* srv;  // null: the home tab
    std::deque<Line> lines;
    long long added = 0;  // lines ever put in: lines[i] is line number added - lines.size() + i
    std::string topic, modes, key;
    std::map<std::string, Nick> nicks;  // by irc_lower(nick)
    int activity = 0, unread = 0;       // 0 none, 1 data, 2 msg, 3 hilight
    bool joined = false, want = false;  // want: ours to rejoin after a reconnect
    bool naming = false;                // a NAMES list is coming in
    bool web_dirty = false, web_nicks = false;
};
struct Server {
    std::string name;  // [server.<name>]
    SS state = SS::DISCONNECTED;
    std::string nick, network, umodes, prefix_modes = "ov", prefix_chars = "@+", chantypes = "#&", chanmodes = "b,k,l,imnpst";
    std::set<std::string> caps_ls, caps;
    Buffer* status = nullptr;
    // shared with its network task (net.cpp), always under Core::mu
    bool want = false, dead = false;    // should be connected; removed
    unsigned gen = 0;                   // a new number: drop the connection and start over
    std::deque<std::string> sendq;
    double tokens = 5;                  // flood control: 5 lines at once, then one every 2 s
    long long tokens_at = 0, retry_at = 0, up_at = 0, rx_at = 0, ping_at = 0, ctcp_at = 0;  // ms
    int fails = 0, lag_ms = 0, nick_tries = 0;
    bool away = false;
    std::string inbuf;
};
struct CmdInfo { const char *name, *usage, *summary, *aliases; };
extern const std::vector<CmdInfo> COMMANDS;

struct Core {
    std::recursive_mutex mu;  // ponytail: one lock for everything; every screen and network task takes it briefly
    Ini cfg;
    Theme theme;
    std::vector<std::unique_ptr<Buffer>> bufs;
    std::vector<std::shared_ptr<Server>> servers;
    Buffer *home = nullptr, *active = nullptr;
    unsigned ver = 0;         // changes with anything a terminal draws
    bool save = false;        // cfg changed: main.cpp writes it to flash
    // what the board does; unset on a PC
    std::function<void(const std::string&)> cast;  // JSON to every browser, unset with none attached
    std::function<void(std::shared_ptr<Server>)> start_net;
    std::function<std::string(const std::string&)> hash_pw;
    std::function<std::string()> board_status;
    std::function<void()> wifi_apply, web_apply, login_changed, reboot;
    std::function<long long()> now_ms;

    void init(const Ini& c);
    std::string opt(const std::string& sec, const std::string& k) const;  // the setting, else its default
    bool on(const std::string& sec, const std::string& k) const { std::string v = opt(sec, k); return v == "on" || v == "true" || v == "yes" || v == "1"; }
    Buffer* open(Server* s, BT t, const std::string& name);
    Buffer* find(Server* s, const std::string& name);
    Buffer* by_id(int id);
    void close(Buffer* b);
    void select(Buffer* b);
    void print(Buffer* b, LK k, const std::string& text, const std::string& nick = "", bool self = false);
    void exec(Buffer* b, const std::string& text);  // what was typed in tab b: a command or a message
    void tick();                                    // ~10 times a second: timers, updates to the browsers
    // the network task
    void connected(Server* s);
    void disconnected(Server* s, const std::string& why);
    void feed(Server* s, const char* d, size_t n);
    std::vector<std::string> take(Server* s);       // the lines that may go out now
    void send(Server* s, std::string l);
    // webmsg.cpp: iSekur's own webchat protocol
    std::vector<std::string> web_snapshot();
    std::vector<std::string> web_input(const std::string& json);  // the answers for that browser only
    std::string web_buf(Buffer* b, bool nicks);
    std::string web_lines(Buffer* b, const char* t, size_t from, size_t to);
    std::string web_line(const Line& l);
    std::string web_order();
    std::string web_theme();
    std::string web_stat();
    void web_flush();

private:
    int next_id = 1;
    time_t line_ts = 0;  // the server-time of the line being read
    std::string last_stat;
    void line(Server* s, const Msg& m);
    void numeric(Server* s, const Msg& m);
    void mode(Server* s, Buffer* b, const Msg& m);
    void message(Server* s, const Msg& m);
    void command(Buffer* b, const std::string& cmd, std::string args);
    void say(Buffer* b, const std::string& text, LK k);
    void set(Buffer* b, std::string args);
    void server_cmd(Buffer* b, std::string args);
    Server* add_server(const std::string& name);
    Server* by_name(const std::string& name);
    void drop_server(Server* s);
    void changed(Buffer* b, bool nicks = false) { b->web_dirty = true, b->web_nicks |= nicks, ver++; }
};
struct Key { const char *sec, *key, *def, *choices; bool secret; const char* group; };
extern const std::vector<Key> KEYS;  // every setting; sec "server": each [server.<name>]
std::string net_label(const Server* s);

// ---- tui.cpp: one SSH terminal ---------------------------------------------
struct Cell { uint32_t ch = ' '; Style st; bool operator==(const Cell& o) const { return ch == o.ch && st == o.st; } };
struct Tui {
    Core& c;
    int w = 80, h = 24;
    bool quit = false;
    explicit Tui(Core& core) : c(core) {}
    void resize(int cols, int rows);
    void input(const char* d, size_t n);  // keys, as the terminal sends them
    std::string render();                 // the escapes that bring its screen up to date, "" if it is
    static std::string enter(), leave();

private:
    std::vector<Cell> shown, g;
    std::string line, esc, saved, ret;
    size_t cur = 0, hist_at = 0;
    std::deque<std::string> hist;
    bool paste = false, stale = true;
    long long bottom = -1;  // scrolled back: the line number at the bottom; -1: the newest
    int scr_buf = 0, page = 10;
    unsigned seen = ~0u;
    std::string clock, comp_head, comp_tail;
    std::vector<std::string> comp;
    size_t comp_at = 0;
    void key(uint32_t cp);
    void sequence(const std::string& s);
    void enter_key();
    void complete();
    void step(int d);
    void scroll(int d);
    int put(int x, int y, int x1, const std::string& s, Style st);
    void fill(int x, int y, int x1, Style st);
    void chat(int x, int y0, int x1, int y1);
};
