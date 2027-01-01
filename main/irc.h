// iSekur lite: the state every screen shares (SSH terminal, webchat, USB console). No ESP-IDF in here: test/ builds it on a PC.
#pragma once
#include <atomic>
#include <cstdint>
#include <ctime>
#include <array>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#define ISEKUR_VERSION "0.4.0-esp32"

// ---- text.cpp: lifted from iSekur ------------------------------------------
using Ini = std::map<std::string, std::map<std::string, std::string>>;
using RGB = int32_t;  // 0xRRGGBB, -1 = terminal default
enum { A_BOLD = 1, A_ITALIC = 2, A_UNDER = 4, A_REV = 8, A_DIM = 16 };
struct Style { RGB fg = -1, bg = -1; int attr = 0; bool operator==(const Style& o) const { return fg == o.fg && bg == o.bg && attr == o.attr; } };
struct Theme {
    std::string name;
    std::map<std::string, Style> el;
    std::vector<RGB> nicks;
    std::map<std::string, std::string> layout, formats;  // formats: status and prompt
    RGB self_nick = -1;  // own_nick_color: your nick in a color none of the palette has (tools/pack.py works it out, as iSekur does); -1 none
    Style star;         // the *snotices, *channels and *raw tabs at rest (star_style)
    Style get(const std::string& k, const char* other = "default") const;
    std::string lay(const std::string& k, const std::string& def) const;
};
Style note_style(const Theme& t);  // the INFO badge: [colors] note, else made from hilight
Style star_style(const Theme& t);
RGB readable(RGB c, RGB bg);       // c, or if it doesn't read on bg (4.5:1), c toward black or white until it does
struct Msg {
    std::map<std::string, std::string> tags;
    std::string prefix, nick, cmd;
    std::vector<std::string> params;
    const std::string& p(size_t i) const;  // "" if missing
    const std::string& last() const { return p(params.empty() ? 0 : params.size() - 1); }
};
std::string trim(const std::string& s);
std::vector<std::string> split(const std::string& s, char sep);
std::string lock_key(const std::string& ip);  // what failed logins are counted by: IPv4 as it is, IPv6 by its /64 (one person has all of that)
std::string word(std::string& rest);  // takes the first word ("in quotes" too) off rest
Ini ini_parse(std::string_view text, bool comments);
std::string ini_write(const Ini& ini);
RGB parse_color(const std::string& s);
std::string rgb_hex(RGB c);
extern std::string_view themes_blob;  // every theme file, each after a "%%name" line
extern std::string user_themes;       // the same, for the catalog's themes installed with /theme install (NVS "themes")
std::vector<std::string> theme_names();
bool load_theme(const std::string& name, Theme& out);
// a theme's [formats] status or prompt laid out: (text, is it a value) runs; a {...} with an empty $word in it is left out
std::vector<std::pair<std::string, bool>> bar_format(const std::string& in, const std::map<std::string, std::string>& vars);
RGB nick_rgb(const Theme& t, const std::string& nick);
uint32_t utf8_next(const std::string& s, size_t& i);
bool legacy_charset_ok(const std::string& name);
std::string from_legacy(const std::string& in, const std::string& charset);  // the network's bytes as UTF-8
std::string to_legacy(const std::string& in, const std::string& charset);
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
std::string iso_time(time_t t, const char* frac = ".000Z");  // 2026-12-15T07:30:09.000Z
std::string unb64(const std::string& s);
std::string escape_tag(const std::string& v);
std::string fmt_dur(long up);                      // 28s, 1h2m5s, 3d4h5m
std::string mirc_strip(const std::string& s);      // without colors and bold
long long parse_span(const std::string& w);        // "2h", "1d12h", "30": seconds (a bare number: minutes); 0 if not
std::string ign_mask(const std::string& entry, time_t* until = nullptr, std::string* types = nullptr);  // /ignore's "mask,types=epoch"
std::string ign_addr(const std::string& nick, const std::string& userhost, int type);                    // mIRC's address types 0-9

// ---- core.cpp --------------------------------------------------------------
// one setting as the Settings windows show it (the webchat's and the console's): where it is kept, its value, default, and the group it sits in
struct SetRow { std::string sec, key, val, def, cat, head, help; bool secret = false; std::vector<std::string> choices; };
enum class LK : uint8_t { MSG, ACTION, NOTICE, JOIN, PART, QUIT, NICK, MODE, TOPIC, INFO, ERROR, HOST };  // HOST (last: the numbers are kept in files): someone's host (CHGHOST) or real name (SETNAME)
// what few lines have, kept apart: a Line is 120 bytes on the board without it, and a deque's 512-byte block takes four instead of two
struct LineMore {
    std::string em;  // its previews for the webchat (JSON)
    std::vector<std::string> cards;  // and for the terminal
    std::string whisper;  // a private message shown in a channel's tab (+draft/channel-context): the other side's nick
};
struct Line {
    time_t ts;
    LK kind;
    std::string nick, text;
    bool self = false, hilight = false, e2e = false;
    char badge_kind = 0;  // 'i' an INFO badge before the text, as iSekur's notices, 's' a server's notice to its opers (snote_parse), 'n' /names' grid, 'm' a MOTD, 'w' a whois (one line of several rows, see whois_text), 'h' /help (the same, see help.cpp), 't' 'l' the /list table's header and rows
    long long id = 0;
    std::string msgid = {};  // IRCv3, what /reply, /react and REDACT point at
    long long typed_at = 0, fx_at = 0;  // typing_effect: when it started typing itself out (ms); e2e_effect: when it started (de)crypting
    std::shared_ptr<LineMore> extra = {};
    const LineMore& more() const { static const LineMore none; return extra ? *extra : none; }
    LineMore& edit() { if (!extra || extra.use_count() > 1) extra = std::make_shared<LineMore>(more()); return *extra; }  // a copied line's stays its own
};
// a line of *snotices (badge_kind 's') told apart, see snotice.cpp
struct Snote {
    std::string label, nick, host;  // CONNECT, OPER...; who it is about (none: ""), and where they are from
    char cls = 0;                   // its color: c connect, q exit, k bans, kills and refusals, o opers, l links, s spam, v the rest
    bool alert = false;             // to act on: a highlight
    std::vector<std::pair<char, std::string>> parts;  // the text: 'n' the nick, 'd' dim (hosts, addresses), 'r' a reason, 't' plain
};
Snote snote_parse(const Line& l);
Style snote_style(const Theme& t, const Snote& n);  // the color of its label
constexpr size_t WHOIS_LABEL = 11;  // a whois row's label column (whois_text)
std::string whois_text(const std::map<std::string, std::string>& w);
const char* whois_key(const std::string& block);  // "whowas" for a whowas' block (it says when), else "whois": the [formats] key that words it
// a theme's [formats] whois or whowas: that block in the theme's own rows, colored with mIRC codes. "\v" in one: where the rows it wraps onto start
std::vector<std::string> whois_own(const std::string& format, const std::string& block);
// how long the "Topic: " or "Topic of #chan: " before a channel's topic is, 0 on other lines: the console draws it bold and the topic in the
// chat's color, apart from the lines around it (the webchat's TOPIC_RE)
inline size_t topic_label(const Line& l) {
    if (l.kind != LK::TOPIC || (l.text.rfind("Topic: ", 0) && l.text.rfind("Topic of ", 0))) return 0;
    size_t at = l.text.find(": ");  // a channel's name has no spaces
    return at == std::string::npos ? 0 : at + 2;
}
// e2e_effect, as iSekur's: a line (de)crypts in E2E_FX_MS. Incoming: noise settles into the text, left to right with a little scatter;
// your own: a band of noise sweeps over it. Text char i of n at now: the glyph to draw instead, or 0 to draw it as is
constexpr long long E2E_FX_MS = 450;
inline uint32_t e2e_glyph(const Line& l, size_t i, size_t n, long long now) {
    double p = (double)(now - l.fx_at) / E2E_FX_MS;
    if (p >= 1 || n == 0) return 0;
    uint32_t h = (uint32_t)(i * 2654435761u) ^ (uint32_t)l.fx_at;
    h ^= h >> 13, h *= 0x5bd1e995u, h ^= h >> 15;
    if (l.self) {
        double w = n / 4.0 < 3 ? 3 : n / 4.0, pos = p * (n + w) - w;
        if (i < pos || i >= pos + w) return 0;
    } else if (p >= (i + (h % 100) / 25.0) / (n + 4.0)) return 0;
    static const char CH[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    return (uint32_t)CH[(h + (uint32_t)(now / 45) * 40503u) % 64];  // a new glyph ~22 times a second
}
enum class BT { STATUS, CHANNEL, QUERY };
enum class SS { DISCONNECTED, CONNECTING, REGISTERING, CONNECTED };
struct Nick { std::string nick, prefix; bool away = false; time_t spoke = 0; std::string host, account, realname; bool bot = false; Nick() = default; Nick(std::string n, std::string p) : nick(std::move(n)), prefix(std::move(p)) {} };  // spoke: /quiet smart; host user@host, account, realname: when known (userhost-in-names, extended-join, WHOX, CHGHOST...)
struct Server;
struct Buffer {
    int id;
    BT type;
    std::string name;
    Server* srv;  // null: the home tab
    std::deque<Line> lines;
    long long added = 0;  // lines ever put in: lines[i] is line number added - lines.size() + i
    std::string topic, modes, key;
    std::deque<std::string> sent;  // the lines typed here, in the console or a browser, for Up: memory only (Core::keep_sent)
    std::map<std::string, Nick> nicks;  // by irc_lower(nick)
    int activity = 0, unread = 0;       // 0 none, 1 data, 2 msg, 3 hilight
    bool joined = false, want = false;  // want: ours to rejoin after a reconnect
    bool naming = false;                // a NAMES list is coming in
    bool names_got = false, names_show = false;  // no_implicit_names: this join's member list was asked for; show it when it's in
    bool web_dirty = false, web_nicks = false;  // web_nicks: the whole nick list goes; web_nk: just these (irc_lower)
    std::set<std::string> web_nk;
    time_t joined_at = 0, log_end = 0;  // log_end: the midnight that ends the day of log_file
    std::string log_file;               // the log "--- Log opened" went to
    bool muted = false;  // /mute: nothing lights up
    std::map<std::string, long long> typing;  // +typing: irc_lower(nick) -> until when (ms)
    time_t read_sent = 0;                     // draft/read-marker: the last MARKREAD we sent
    long long join_id = 0;                    // the "You have joined" line: history goes above it
    char quiet = 0;      // /quiet: 0 shows joins and the rest, 'a' hides them, 's' but for who spoke lately
    bool quiet_typing = false;  // made quiet by /typing, not by you
    bool collapsed = false;     // /fold, on a network's tab: its channels are out of the tab list; on the console: the tabs under it
    bool placed = false;        // /move put it there: autosort leaves it be
};
struct Server {
    std::string name;  // [server.<name>]
    int typed_in = 0;       // the tab a command was last typed in, and when: where the server's answers to it go
    time_t typed_at = 0;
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
    bool away = false, auto_away = false;  // auto_away: autoaway said so
    struct E2E { std::string nick, salt, key; bool mine = false, ok = false; std::string pend; };  // /e2e with one nick; mine: we invited
    std::map<std::string, E2E> e2e;                // irc_lower(nick) ->
    std::map<std::string, std::string> chan_e2e;   // irc_lower(#chan) -> key
    std::string inbuf;
    std::deque<std::pair<std::string, int>> echo_wait;  // echo-message: what we sent, and the bouncer client it came from
    bool monitor = false, notify_sent = false;  // notify: the server has MONITOR; our list went to it
    long long ison_at = 0;                      // notify without MONITOR: the last ISON
    std::set<std::string> online;               // notify: irc_lower nicks seen online
    std::string account;                        // logged in to services as (900), "" = not, or the network doesn't say
    std::string keep;                           // keep_nick: the nick that was in use when we connected, wanted back; "" = we have ours
    long long keep_try = 0, keep_at = 0;        // our NICK for it, unanswered; when to try again (ms)
    bool keep_up = false, keep_offered = false;  // somebody has it, as last heard; /ghost was suggested on this connection
    int raw_id = 0;                             // /rawlog: its tab
    struct ListEntry { std::string chan; int users; std::string topic; };
    std::vector<ListEntry> list;  // /list: the 322s, kept after the 323 so sort and filter redraw them
    size_t list_seen = 0;         // how many came, the ones dropped (past LIST_MAX) too
    struct BanEntry { std::string mask, setter; time_t ts; };
    struct BanList { std::string chan, err; char mode = 'b'; std::vector<BanEntry> v; bool loading = false; time_t at = 0; };
    BanList bl;  // the list the webchat's ban window asked for last
    std::string whois;  // irc_lower(nick) between its 311 and 318 (a whowas: 314 and 369)
    std::map<std::string, std::string> who;  // what that whois said so far, by label ("nick": the nick itself)
    int cap_wait = 0;       // CAP REQ lines not answered yet
    std::string statusmsg;  // 005 STATUSMSG: the prefixes a message to part of a channel may have (@#chan)
    std::set<std::string> who_auto;  // channels whose WHO (after our join) is coming: its replies aren't shown
    int ctcp_buf = 0;   // the tab the last /ctcp was typed in: its replies show there
    std::string self_ctcp;  // the last CTCP we got from ourselves, and when: its second copy is dropped
    long long self_ctcp_at = 0;
    bool listing = false, list_rev = false;
    char list_sort = 'u';         // 'u' users, 'n' name
    std::string list_filter;
    std::set<std::string> join_focus;  // irc_lower(#chan) of a /join typed: its JOIN takes focus
    // ircv3.cpp
    struct Hist { std::string target; std::vector<Line> lines; };
    std::map<std::string, Hist> hist;        // open chathistory batches, by id
    struct Multi { Msg open; std::string cmd = "PRIVMSG"; std::vector<std::string> lines; };
    std::map<std::string, Multi> multi;      // draft/multiline batches being received, by id
    // netsplit / netjoin batches: their QUITs / JOINs per tab (the first 20 nicks and a count), one line each at the end
    struct Split { bool join; std::string a, b; std::map<std::string, std::pair<std::vector<std::string>, int>> who; };
    std::map<std::string, Split> splits;
    int label_buf = 0, label_next = 1;       // labeled-response: a typed command is running for that tab: its lines get labels
    unsigned long wrote = 0;  // lines sent that say or do something, not what the client asks by itself
    bool names_off() const { return caps.count("no-implicit-names") || caps.count("draft/no-implicit-names"); }  // no NAMES after a JOIN
    time_t join_hold = 0;                    // join_wait: the autojoin waits for 396 (the hidden host) until then
    // avatars (IRCv3 metadata, the "avatar" key): irc_lower(nick) -> its picture's https:// address; ours too
    std::map<std::string, std::string> avatars;
    std::string av_sent;                     // ours as last sent; "" = none
    std::set<std::string> av_ask;            // irc_lower(nick)s a /avatar asks about: their 761 / 766 is shown
    std::map<std::string, time_t> av_sync;   // irc_lower(#chan) -> when to ask for its avatars again (774); 0: asked
    bool soju() const { return caps_ls.count("soju.im/bouncer-networks") > 0; }
    bool has_avatars() const { return caps.count("draft/metadata-2") > 0 && !soju(); }  // soju takes only its own metadata keys
    std::set<std::string> blocked;           // bouncer_ignores: irc_lower(nick)s soju has blocked; told again on every connect, never in the settings
    bool blocks = false;                     // soju took our subscription to them: /ignore nick goes there
    int sts_port = 0;                        // STS: TLS on this port whatever the config says (an upgrade)
    bool conn_tls = false;                   // this connection is TLS with the certificate checked (set by the network task)
    bool utf8only = false;                   // ISUPPORT UTF8ONLY: the legacy charset stays off
    bool markread_off = false;               // draft/read-marker refused (not logged in): quiet until a login
    int label_tab = 0;                       // while a labeled reply is handled: the tab its command was typed in
    std::map<std::string, int> labels, batch_labels;  // label -> the tab it was typed in; batch id -> the label's tab
    time_t hist_since = 0;                   // the newest line we had when it dropped: CHATHISTORY TARGETS asks from there
    int hist_max = 0;                        // 005 CHATHISTORY=n
    std::string tagdeny;                     // 005 CLIENTTAGDENY
    long long typing_at = 0;                 // the last +typing=active we sent
    std::string typing_to;                   // and where
    std::map<std::string, std::string> cap_vals;  // CAP LS values: "sasl" -> "PLAIN,SCRAM-SHA-256"
    std::string sasl_mech, scram_bare, scram_server_sig, scram_nonce;  // the SASL exchange under way
    std::string reg_pass;                    // /register: the password, kept for sasl_pass once it succeeds
    bool pre_away = false;                   // pre_away: the AWAY * we sent while nobody was attached
    bool whox = false;                       // 005 WHOX: WHO takes %fields
    std::string botflag;                     // 005 BOT=B: the WHO flag of a bot
};
struct TempBan { std::string net, chan, mask; time_t at; };
struct Rotate { std::string net, chan; std::vector<std::string> topics; int every; size_t i; long long next; };
bool glob(const std::string& pattern, const std::string& s);  // * and ?
int keep_days(const std::string& v);  // log_keep: "2w" -> 14; 0 keeps all; -1 not one
std::string to_server(const std::string& given, const std::string& args);  // /kill bob you are bad -> KILL bob :you are bad
struct CmdInfo { const char *name, *usage, *summary, *aliases; };
extern const std::vector<CmdInfo> COMMANDS;

// ---- extra.cpp: autoaway, preview, screensaver, twilight ----------------------
struct Cell { uint32_t ch = ' '; Style st; bool operator==(const Cell& o) const { return ch == o.ch && st == o.st; } };
struct Saver {  // the picture on one screen
    void frame(const std::string& kind, int w, int h, long long now, std::vector<Cell>& g);
private:
    struct P { float x, y, vx, vy, ph, sp; int n; };
    std::string kind;
    int w = 0, h = 0;
    long long at = 0, next = 0;
    std::vector<P> p;
    std::vector<uint32_t> glyphs;
    P meteor{};
};
struct Fetch { int buf = 0; long long id = 0; std::string url, show; int status = 0; std::string type, body, post; };  // post: not empty, a POST of it  // a page for a line's preview; show: the link as posted
bool public_ip(uint32_t host_order);
std::string url_host(const std::string& u);
std::string url_join(const std::string& base, const std::string& u);
double sun_altitude(time_t t, double lat, double lon);
bool parse_place(const std::string& s, double& lat, double& lon);
int parse_hhmm(const std::string& s);
std::string tz_rule(const std::string& zone);  // Europe/Berlin, Berlin or a POSIX rule as CET-1CEST,M3.5.0,M10.5.0/3: the rule; "" if none
struct Plugin { const char *name, *desc; };      // iSekur's plugins that are built in here: /plugin
extern const std::vector<Plugin> PLUGINS;
// nick completion's order, as iSekur's: irc_lower(nick) -> rank, smaller first. Those you named in your messages, newest first,
// then those who highlighted you, then the others who spoke; a nick not in it goes after them, by name. The webchat's nickRank is the same
std::map<std::string, long long> nick_rank(const Buffer& b);
void emoji_each(const std::function<void(std::string_view name, std::string_view emoji)>& f);  // emoji.cpp
std::vector<std::pair<std::string, std::string>> emoji_match(const std::string& word);
struct Day { time_t end; std::string name; };  // the local day a time is in: the midnight that ends it, "Thu 10 Dec"
Day day_of(time_t t);
int fold_kind(const Line& l);  // eventshidemgr: 0 joined, 1 left, 2 renamed, 3 host or name changed, 4 mode set, 5 kicked, 6 topic changed; -1 none
inline constexpr size_t MAX_BUFS = 40;  // private messages can't open tabs (memory) without end
struct BncClient {  // an IRC client on the bouncer port; bnc.cpp has its socket, all of it under Core::mu
    int id = 0;
    std::string ip, nick, user, pass, net;
    bool cap_neg = false, cap_time = false, got_user = false, want_auth = false, on = false, done = false;
    std::set<std::string> caps;  // what it asked for: server-time, echo-message, batch, draft/chathistory, away-notify...
    bool passive() const { return caps.count("causal.agency/passive") > 0; }  // pounce's: it isn't you being there (a logger, a notifier)
    bool sasl = false, authed = false;  // logging in by SASL PLAIN; the login was right
    int fails = 0;
    std::deque<std::string> out;  // lines for it, without \r\n
    size_t out_bytes = 0, room = 256 * 1024;  // room: more waiting than that and it goes; the welcome may take more (bnc_login)
};
struct WifiNet { std::string ssid; int rssi = 0; bool open = false; };
struct Upload { int buf = 0; std::string name, data, services, expire, field; std::string url = {}, err = {}, host = {}; };  // dropzone: a file to a host; url or err come back
bool scrypt(const std::string& pass, const std::string& salt, uint32_t N, uint32_t r, uint32_t p, std::string& out, size_t len);  // e2e.cpp
std::string e2e_key(const std::string& pass, const std::string& salt);
std::string e2e_seal(const std::string& key, const std::string& plain, const std::string& aad);
bool e2e_open(const std::string& key, const std::string& sealed, std::string& plain, const std::string& aad);
std::string hmac256(const std::string& key, const std::string& msg);  // "" if it failed
std::string sha256(const std::string& msg);
std::string rnd_bytes(size_t n);
std::string backup_seal(const std::vector<std::pair<std::string, std::string>>& files, const std::string& key, const std::string& salt);
std::string backup_salt(const std::string& in);
bool help_has(const std::string& name);  // help.cpp: /help <name> has its details
const CmdInfo* find_command(const std::string& name);  // name or alias, no "/"
// where in a command's usage what's typed after it is: "at", the fields (from, to) of the usage; opts, the fixed words that fit; bad: none does
struct UsageAt { std::vector<std::pair<size_t, size_t>> at; std::vector<std::string> opts; bool bad = false; };
UsageAt usage_at(const std::string& usage, const std::string& args);
bool nick_arg(std::string usage, size_t i, const std::string& first);  // does word i of the arguments take a nick?
bool avatar_ok(const std::string& url);  // ircv3.cpp: a picture's https:// address
std::string perform_show(const std::string& v);  // "/cmd && /cmd" as shown: passwords as ********
struct Key;
const Key* key_info(const std::string& sec, const std::string& k);
size_t guide_pages();
const std::vector<const char*>& guide_page(size_t i);
bool ver_newer(const std::string& a, const std::string& b);  // update.cpp: 0.2.0-esp32 after 0.1.9
std::string ota_check(const std::string& img, const std::string& sha, std::string& version);
bool backup_open(const std::string& in, const std::string& key, std::vector<std::pair<std::string, std::string>>& out, std::string& err);
std::string pbkdf2_sha256(const std::string& pass, const std::string& salt, uint32_t iter);
struct LogFile { std::string net, name, day, path; long long size = 0; };
struct LogHit { std::string name, day; size_t at; Line line; };  // a search hit: the chat and day it is in, its row there
std::vector<Line> log_read(const std::string& path, bool* cut);
bool log_event(const Line& l);  // a line the logs hide with the events
struct Pl;
// the theme pickers' list: the catalog's state (0 loading, 1 here, 2 unreachable), its themes not installed here, the installed
// ones that came from it (they can go), those with a newer version there, and each entry's author, description...
struct ThemeCat { int st = 0; std::vector<std::string> avail, own, upd, newer; std::map<std::string, std::map<std::string, std::string>> info; };
struct Panel { std::vector<std::string> lines; double sky = -1; std::vector<std::pair<std::string, std::string>> actions; };  // on its page: how it is, and buttons (label, /plugin <name> args)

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
    std::function<void()> wifi_apply, web_apply, login_changed, reboot, ntp_apply, power_apply;
    // /lock (cmds.cpp): with general.lock on and a lock password, the console and the webchat show only a password box: at
    // startup, on every SSH attach, after /lock or Alt+S, after lock_idle minutes without a key, and once nobody was on for 30 s.
    // ponytail: it hides the session (the webchat gets none of it while locked); the settings in flash aren't encrypted by it
    std::atomic<bool> locked{false};
    std::string lock_msg;  // the box's error line
    char lock_anim = 0;    // the console's lock screen: 'l' the box drops in, 'f' it shakes (a wrong password)
    long long lock_anim_at = 0;
    int lock_fails = 0;
    long long lock_wait = 0;
    std::function<bool(const std::string& pass, const std::string& hash)> check_pw;  // the board's; unset: pbkdf2_sha256 here
    bool lock_on() const;
    void set_lock(bool on, bool saver = true);  // saver: screensaver.on_lock starts one behind the box
    void unlock(const std::string& pass);
    bool lock_busy = false;  // a password is being checked
    void lock_try(const std::string& pass, const std::string& then, std::function<void(const std::string&)> done);  // done(""): right, else the line to show
    // slow sums (a second of PBKDF2): the job in a task of the board's, off mu, then done(its result) under mu; unset, or no memory for the task (false): at once
    std::function<bool(std::function<std::string()> job, std::function<void(const std::string&)> done)> work;
    void run(const std::function<std::string()>& job, const std::function<void(const std::string&)>& done) { if (!work || !work(job, done)) done(job()); }
    std::string lock_json() const;
    void lock_cmd(Buffer* b, const std::string& args);
    void lock_tick();
    unsigned exits = 0;  // /exit: every SSH console closes when it changes
    void exit_cmd(Buffer* b, const std::string& cmd, std::string args);
    void fold(Buffer* st);  // a network's channels, or the console's tabs, out of the tab list, and back (/fold, the webchat's arrow)
    Buffer* head(const Buffer* b) const { return b->srv ? b->srv->status : home; }  // the tab b is listed under: its network's, or the console
    bool console_tabs() const { return bufs.size() > 1 && !bufs[1]->srv; }          // *guide, *about: open() puts them right after it
    int tab_num(const Buffer* b) const;          // the number a tab shows and /win takes: the console 0, the first network 1 and so on; -1: a tab under the console has none
    std::string num_tag(const Buffer* b) const { int n = tab_num(b); return n < 0 ? "" : std::to_string(n) + ":"; }  // "3:", before its name
    Buffer* by_num(const std::string& n) const;  // null: not a number, or no such tab
    void go_console();                           // Alt+0: to the console, and there, back to the tab it was opened from
    int console_from = 0;                        // that tab's id
    void mark_all_read();                        // /markall, Ctrl+R: no tab has news, here or (draft/read-marker) on your other clients
    std::function<std::string()> cfg_load;  // /reload: the settings as kept in flash
    std::string web_themecat();             // the webchat's theme picker: the installed ones and the catalog's
    ThemeCat theme_cat() const;
    void theme_catalog(std::function<void(bool ok)> then);  // index.json (kept 5 minutes), then then(ok) under mu
    std::string value_err(const std::string& sec, const std::string& k, const std::string& v) const;  // /set refuses it, /checkconf lists it; "" fine
    void conf_cmd(Buffer* b, const std::string& cmd);  // /save, /reload, /checkconf
    std::function<void(std::function<void(const std::vector<WifiNet>&)>)> wifi_scan;  // the board scans, then done(list) under mu
    std::string login_check(const std::string& user, const std::string& pass) const;  // "" or what is wrong
    void set_login(const std::string& user, const std::string& hash);
    // SSH keys that log in without the password ([login] ssh_keys: "type base64 comment" entries, commas between);
    // ssh-copy-id adds them, /login keys lists and removes them
    std::string ssh_key_add(const std::string& line);  // "" or why not
    bool ssh_key_ok(const std::string& type, const std::string& b64);
    std::vector<std::string> ssh_keys();
    std::string set_wifi(const std::string& ssid, const std::string& pass);
    static std::string wifi_check(const std::string& ssid, const std::string& pass);
    std::function<std::string()> clock_status;  // where the time came from
    std::function<long long()> now_ms;
    std::function<void(const Fetch&)> fetch;  // gets url, then calls fetched()
    std::function<void(Upload&&)> upload;     // sends it, then calls uploaded()
    // e2e.cpp; kdf: scrypt in a task of the board's, then done(key) under mu; unset: at once
    std::function<void(const std::string& pass, const std::string& salt, std::function<void(const std::string&)> done)> kdf;
    using E2E = Server::E2E;
    bool e2e_on(const Buffer* b) const;
    std::string e2e_out(Buffer* b, const std::string& body);
    bool e2e_in(Server* s, const std::string& to, const std::string& from, bool chan, std::string& text);
    void e2e_cmd(Buffer* b, std::string args);
    // backup.cpp
    void backup_cmd(Buffer* b, const std::string& args);
    void restore_cmd(Buffer* b, const std::string& args);
    // update.cpp; the board's ota.cpp fills the hooks
    void update_cmd(Buffer* b, const std::string& args);
    // /split (cmds.cpp): a second tab in the SSH console
    Buffer* split_buf = nullptr;
    int split_mode = 0;  // 0 by the width, 1 side by side, 2 one over the other
    void split_cmd(Buffer* b, const std::string& args);
    // /web and /bnc (cmds.cpp). serve_state("web"|"bnc"): "port 443" while it listens, "" when not; serve_restart: closes and opens it again
    std::function<std::string(const std::string&)> serve_state;
    std::function<void(const std::string&)> serve_restart;
    void serve_cmd(Buffer* b, const std::string& what, std::string args);
    // /theme install|update|remove (cmds.cpp): the catalog's themes, kept in user_themes (text.cpp); themes_save: main.cpp writes them
    std::function<void(const std::string& url, size_t cap, std::function<void(bool ok, const std::string& body)> done)> get_file;  // done under mu
    bool themes_save = false;
    void theme_cmd(Buffer* b, std::string args);
    unsigned bells = 0;  // bell_notifications: one more for each private message, mention or invite; the console rings when it changes
    // help.cpp
    void help_cmd(Buffer* b, const std::string& args);
    void guide_cmd(Buffer* b, const std::string& args);
    size_t guide_at = 0;
    void update_got(std::string img, const std::string& sha, const std::string& from, bool force = false);  // under mu
    bool ota_busy = false, ota_force = false;
    std::function<std::string()> ota_info, ota_rollback;    // "slot ota_0, kept"; rollback: "" or why not
    std::function<void(const std::string& url)> ota_get;    // downloads url and url.sha256, then update_got()
    std::function<void(std::string img)> ota_flash;         // writes it (main task) and starts it
    std::string backup_file, restore_file;  // the last /backup made (https://<board>/backup.isebak); a file sent for /restore
    std::function<std::vector<std::pair<std::string, std::string>>()> board_files;  // what only the board has: its certificate
    std::function<void(const std::vector<std::pair<std::string, std::string>>&)> board_restore;
    void e2e_ctcp(Server* s, const std::string& nick, const std::string& verb, const std::string& arg);
    void e2e_note(Server* s, const std::string& nick, LK k, const std::string& text);
    void e2e_keep(Server* s);
    void e2e_load(Server* s);
    void make_key(Server* s, const std::string& pass, const std::string& salt, std::function<void(Server*, const std::string&)> then);
    bool next_e2e = false;  // print(): the line came or goes encrypted
    std::string next_whisper;       // print(): Line::whisper
    std::string say_to;             // say(): a private answer to a line of this tab, not the tab itself
    // bouncer.cpp
    std::vector<std::shared_ptr<BncClient>> bncs;
    int bnc_next = 1, bnc_from = 0;  // bnc_from: the client a line came from (it doesn't get it back)
    std::function<void()> bnc_apply;
    void bnc_line(BncClient& c, const std::string& line);
    void bnc_login(BncClient& c, bool ok);
    void bnc_put(BncClient& c, const std::string& line);
    void bnc_relay(Server* s, const std::string& line, const std::string& time = "", const char* need = nullptr);  // need: only clients with that cap
    void bnc_from_server(Server* s, const std::string& raw, const Msg& m);
    int bnc_add(std::shared_ptr<BncClient> c);
    void bnc_drop(int id);
    bool uploading = false;
    std::string drop_check(int buf, size_t size);         // "" or why not
    void drop_take(int buf, const std::string& name, std::string&& data);
    void uploaded(const Upload& u);

    // extra.cpp
    std::atomic<int> screens{0};                        // SSH terminals attached
    long long key_at = 0, moved_at = 0, gone_at = 0;    // the last key; the last sign of anyone; the last moment somebody was attached
    bool spoke = false;                                 // you sent a message or command since autoaway last looked
    std::string saver, last_saver;                      // the screensaver running, "" none
    Saver web_saver;
    std::vector<Cell> web_shown;
    int web_w = 0, web_h = 0;
    bool web_full = false, tw_moving = false;
    float tint[3] = {1, 1, 1};                          // what every color is multiplied by now
    unsigned tint_ver = 0;
    long long tw_off = 0, tw_preview = 0, extra_at = 0;
    long tw_hold = 0;
    bool attached() const;
    void poke(bool move = false);
    bool saver_start(std::string kind);
    double night(time_t t) const;
    bool tinted() const;
    Style shade(Style s, RGB under, bool web = false) const;              // s under the tint; under: what is behind a style without a background
    std::string twilight_cmd(std::string args);
    void preview(Buffer* b, Line& l);
    void fetched(const Fetch& f);
    void extras();
    bool sts_target(Server* s, int& port);  // a plain network the server (or a stored policy) wants on TLS: its port
    void autojoin_now(Server* s);  // after 001 (or the hidden host, join_wait): the channels of open tabs and of the autojoin list
    // plugins.cpp: autosort, awaylog, seen, remind, pmguard, pasteguard, push
    std::shared_ptr<struct Pl> pl;
    std::function<void(const std::string& url, const std::string& text, std::function<void(int status, const std::string& body)> done)> http_post;  // done under mu
    void plug_tick(), plug_panel(const std::string& n, Panel& p), sort_tabs();
    void plug_line(Server* s, const Msg& m);
    bool plug_hold(Server* s, const std::string& nick, const std::string& text, bool action);  // pmguard: true, held
    void plug_msg(Server* s, Buffer* b, const Msg& m, const std::string& text, LK k, bool chan, bool hil);
    bool plug_paste(Buffer* b, const std::vector<std::string>& lines);  // pasteguard: true, taken
    bool plug_paste_on(Buffer* b) const;
    bool multi_paste(Buffer* b, const std::vector<std::string>& lines);  // draft/multiline: a paste of chat as one message; true: sent
    bool plug_command(Buffer* b, const std::string& cmd, std::string args);  // true: done
    // cmds.cpp: the smaller commands
    std::vector<TempBan> tempbans;
    std::vector<Rotate> rotates;
    int alias_depth = 0;
    bool no_log = false;  // /grep: what it prints isn't logged
    bool more_cmd(Buffer* b, const std::string& cmd, std::string args);
    std::map<std::string, std::string> keymap() const;  // keys.cpp: "M-Right" -> "next_server", the defaults and [keys]
    std::vector<std::pair<std::string, std::string>> arg_names(const Buffer* b, const std::string& cmd, const std::vector<std::string>& before) const;  // the names known for a command's next word, with a note
    std::string web_cmds() const;                        // its "cmds": the commands and your aliases
    std::string web_keys() const;                        // the webchat's "keys" message
    void keys_cmd(Buffer* b, std::string args);
    std::function<std::string(const std::string&)> sys_part;
    std::function<std::string(const std::string&)> bar_part;  // /statusbar: "up 3h12m", "cpu 4%", "mem 180K·7.6M", "temp 41°C"; "" none  // /sysinfo: the board's "cpu", "memory"...; "" = nothing to say
    bool alias_run(Buffer* b, const std::string& name, const std::string& args);
    int typing_quiet(bool on);  // /typing: quiet channels while it is on; how many changed
    bool ignored(Server* s, const std::string& prefix);
    bool ignore_drops(Server* s, const Msg& m, bool* strip = nullptr);  // this message is one /ignore drops; strip: it only loses its colors
    std::string ignore_types(Server* s, const std::string& prefix);  // [server.X] and -w's [general] ignore, soju's blocked nicks: the types that match
    bool hilight_word(Server* s, const std::string& text);
    void notify_seen(Server* s, const std::string& nicks, bool on, bool all);
    bool keep_refused(const Server* s, const Msg& m) const;  // the server's no to keep_nick's NICK (nobody typed it: not shown)
    void keep_grab(Server* s), keep_offer(Server* s), keep_stop(Server* s);  // take it; suggest /ghost, once; we have it, or chose another
    void keep_sent(Buffer* b, const std::string& line);  // a line typed in b into b->sent, unless it has a password
    void autojoin_open(Server* s);                       // autojoin_sync on: the open channels go in
    void chan_timers();
    void raw_show(Server* s, const char* dir, std::string l);
    void list_table(Server* s);
    // the webchat's ban window (iSekur's ban_list, ban_edit, ban_reply): a channel's +b, +e, +I or +q list
    void ban_list(Buffer* b, char mode);
    void ban_edit(Buffer* b, char mode, bool add, const std::string& mask);
    bool ban_reply(Server* s, const Msg& m);
    bool whois_reply(Server* s, const Msg& m, Buffer* to);
    void whois_show(Server* s, Buffer* b);
    void names_table(Buffer* to, Buffer* c);  // /names and the join's list, as iSekur's table
    std::string web_bans(Buffer* b);
    std::vector<std::pair<std::string, Style>> bar_items(Server* s);  // /statusbar's, for the console and the webchat
    std::vector<std::pair<std::string, std::string>> nick_menu(Buffer* b, const std::string& nick);  // the webchat's right clicks (webmsg.cpp)
    std::vector<std::pair<std::string, std::string>> tab_menu(Buffer* b);
    // ircv3.cpp: history, replies, reactions, typing, redaction, read markers, SASL SCRAM/EXTERNAL, soju's networks
    std::vector<Line>* hist_into = nullptr;  // print(): a chathistory batch is being read, its lines go here
    std::string cur_msgid;                   // the msgid of the line being read
    std::string say_tags, say_prefix;        // say(): client tags on what goes (+draft/reply), and before it as shown
    std::string cert_fp;                     // the board's client certificate, SHA-256 hex (server.tls_cert); "" none
    bool v3_line(Server* s, const Msg& m);   // BATCH, TAGMSG, REDACT, MARKREAD, CHATHISTORY, BOUNCER: true if it was one
    void v3_registered(Server* s);           // after 001
    void hist_fetch(Server* s, Buffer* b);
    void mark_read(Buffer* b);
    void typed(Buffer* b, const std::string& text);  // the input line changed: +typing
    bool tag_ok(Server* s, const char* tag) const;   // the server takes this client tag
    Line* by_msgid(Buffer* b, const std::string& id);
    Buffer* whisper_buf(Server* s, const std::string& id, const std::string& peer);  // the channel tab showing that private message
    std::string quote_of(Buffer* b, const std::string& msgid);  // "↪ bob: what he said" before a reply
    std::string sasl_pick(Server* s);        // the mechanism to use: "" none
    void sasl_step(Server* s, const std::string& in);
    bool avatar_line(Server* s, const Msg& m);  // METADATA and its numerics: true if it was one
    void blocks_start(Server* s);            // bouncer_ignores: subscribe to soju's blocked nicks
    void avatar_start(Server* s);            // connected and the capability is on: subscribe, and send ours
    void avatar_send(Server* s);             // avatar_url to the server: set, or taken away
    void avatar_put(Server* s, const std::string& url);  // "": none
    void avatar_switch(Server* s);           // avatars on / off while connected
    void avatar_forget(Server* s, const std::string& nick);  // unless we still see them: a channel, a query, /notify
    void avatars_drop(Server* s);            // all of them
    void avatar_changed(Server* s, const std::string& key);  // key: irc_lower(nick); goes to the webchat (the console draws none)
    void avatar_keep(Server* s, const std::string& url);     // this network's avatar_url, saved
    std::string avatar_of(Server* s, const std::string& key, const std::string& host);  // "" none, or someone ignored
    std::string web_nick(Server* s, const std::string& key, const Nick& e);
    bool v3_cmd(Buffer* b, const std::string& cmd, std::string args);
    void plugin_cmd(Buffer* b, std::string args);
    Panel panel(const std::string& plugin);
    std::string plugins_json(Buffer* b);
    int fold_flags() const;  // eventshidemgr, as the page reads them: 1 on, 2 names, 16 << kind for each that folds
    bool clock_ok = false;      // the time came (NTP)
    // logs.cpp: only to an SD card
    std::string log_dir;                          // "" without a card
    std::map<std::string, std::string> log_q;     // file -> lines, written once a second
    std::function<void()> sd_apply;               // sd.pins changed
    std::function<std::string()> sd_status;
    void log_line(Buffer* b, const Line& l);
    void nick_changed(Buffer* b, const std::string& nick) { b->web_nk.insert(irc_lower(nick)), ver++; }  // one came, left or is different
    void log_flush();
    void log_close(Buffer* b);  // "--- Log closed ..."; its next line opens it again
    void card_in(const std::string& dir);
    void card_gone(const std::string& why);
    std::vector<LogFile> log_files() const;
    std::vector<LogHit> log_find(const std::string& net, const std::string& name, const std::string& q, bool events, bool* more);  // words anywhere, nick:someone for only theirs; newest day first
    std::pair<std::string, std::string> log_of(Buffer* b);  // where this tab's logs are: the network's and the chat's folder names
    static std::string log_show(const Line& l);             // "HH:MM:SS <nick> text", for the console's window
    std::vector<std::string> web_logs(const std::string& t, std::map<std::string, std::string>& m, Buffer* b);
    long long clock_base = 0;   // before that: time() - uptime

    // a line asked for (the /oper or /register password): the next one typed in that tab, from the side that asked, is it
    Buffer* ask_buf = nullptr;
    std::string ask_label, ask_title;
    std::string board_ip, board_host;  // the board sets them: /web app says where to go
    std::vector<std::string> ask_info;
    bool ask_hidden = true, ask_web = false, from_web = false;  // from_web: what exec() runs came from a browser
    std::function<void(const std::string&)> ask_done;
    // a line asked for in b (hidden: a password); the webchat shows a box with title and info, the console prints info first
    void ask(Buffer* b, const std::string& label, std::function<void(const std::string&)> done, bool hidden = true,
             const std::string& title = "", const std::vector<std::string>& info = {});
    std::vector<WifiNet> wifi_seen;  // the last scan, strongest first: /set wifi.network's choices
    void wifi_list(Buffer* b, bool show);
    void wifi_pick(Buffer* b, const std::string& v);
    std::string web_settings();
    std::vector<SetRow> setting_rows();
    std::vector<std::string> banner_lines(double shine = -99);  // shine: the column a diagonal band of light crosses at the top row (far off: none)
    std::vector<std::string> about_lines(bool web, std::vector<int>* typed = nullptr);  // /about: the banner, then who and where; typed: the lines that type themselves out
    std::vector<std::string> about_full;  // the *about tab's lines in full; about_typed get typed out in turn
    std::vector<int> about_typed;
    long long about_t0 = 0, about_first = 0;  // when it opened; its first line's id
    bool about_lit = false;
    void about_anim();  // the typing and the light across the logo, while the tab is shown
    void about(Buffer* from);  // the *about tab, as iSekur's
    std::string ask_infos() const;  // the Settings window's list  // scans, then wifi_seen; show: prints it in b
    long long typing_until = 0;  // typing_effect: a line is still typing itself out (the console draws more often)
    std::string next_from;       // print(): whom a private message is from, for its hilight_window copy
    int next_hilight = 0;        // print(): 1 a highlight (the hilight_window copy of a line), -1 not one, and no bell
    // check_updates (update.cpp): once a day <update.url>.version, a newer one is said once
    std::string update_ver;      // the newer release, "" none
    long long update_at = 0;
    std::function<void(const std::string& url)> ota_peek;  // gets that small file, then update_seen() under mu
    void update_seen(const std::string& got);
    void update_tick();
    int log_remove(const std::string& net, const std::string& name, const std::string& day);  // delete log files: all, a network's, a chat's, a day's; how many
    void load_history(Buffer* b);  // a new tab starts with the tail of its log (log_history lines)
    void log_prune();            // log_keep: the old days' files off the card
    long long prune_at = 0;
    bool was_attached = false;  // pre_away: someone attached since
    std::string sopt(const Server* s, const std::string& k) const;  // the network's setting, else general's
    bool son(const Server* s, const std::string& k) const { std::string v = sopt(s, k); return v == "on" || v == "true" || v == "yes" || v == "1"; }
    void init(const Ini& c);
    std::string opt(const std::string& sec, const std::string& k) const;  // the setting, else its default
    bool on(const std::string& sec, const std::string& k) const { std::string v = opt(sec, k); return v == "on" || v == "true" || v == "yes" || v == "1"; }
    Buffer* open(Server* s, BT t, const std::string& name);
    Buffer* find(Server* s, const std::string& name);
    Buffer* by_id(int id);
    void close(Buffer* b);
    void select(Buffer* b);
    std::string net_label(const Server* s) const;  // a network's name in the tabs: the one you gave it, else what it calls itself
    Buffer* on_screen(Server* s) const { return active->srv == s && active->name != "*channels" ? active : s->status; }  // the tab on screen if it's this network's and takes lines (not the /list table), else its server tab
    Buffer* typed_tab(Server* s);  // where a command was typed in the last 30 s, for its answer; null: nowhere
    Buffer* snotices(Server* s);   // the server's notices to its opers
    void print(Buffer* b, LK k, const std::string& text, const std::string& nick = "", bool self = false);
    void did(const std::string& text);  // a command's "it's done": the first tab and the status bar, not the chat
    std::string flash;  // that word, until flash_until
    long long flash_until = 0;
    void info_note(Buffer* b, const std::string& text);  // an iSekur notice: its text behind an INFO badge
    char next_badge = 0;
    void exec(Buffer* b, const std::string& text);  // what was typed in tab b: a command or a message
    void user_exec(Buffer* b, const std::string& line);  // exec() of what you did: `spoke` if it sent something (autoaway)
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
    void say(Buffer* b, const std::string& text, LK k);
    Server* by_name(const std::string& name);

private:
    int next_id = 1;
    long long next_line = 1;
    time_t line_ts = 0;  // the server-time of the line being read
    long long stat_at = 0;
    std::string last_stat;
    void line(Server* s, const Msg& m);
    void numeric(Server* s, const Msg& m);
    void mode(Server* s, Buffer* b, const Msg& m);
    void message(Server* s, const Msg& m);
    void command(Buffer* b, const std::string& cmd, std::string args);
    void command_run(Buffer* b, const CmdInfo& info, std::string args);
    void set(Buffer* b, std::string args);
    void server_cmd(Buffer* b, std::string args);
    Server* add_server(const std::string& name);
    void drop_server(Server* s);
    bool autojoin_edit(Server* s, const std::string& chan, const std::string& key, bool add);
    void changed(Buffer* b, bool nicks = false) { b->web_dirty = true, b->web_nicks |= nicks, ver++; }
};
struct Key { const char *sec, *key, *def, *choices; bool secret; const char* group; const char* help = ""; };
std::string key_show(const Key& k, const std::string& v);  // a setting's value as shown: a secret, or a password in perform, as ********
extern const std::vector<Key> KEYS;  // every setting; sec "server": each [server.<name>]
inline bool star_tab(const Buffer* b) { return b->srv && b->type == BT::QUERY && (b->name == "*channels" || b->name == "*snotices" || b->name == "*raw"); }
std::string snote_host(const Buffer* b, const std::string& nick);  // where its newest notice says that nick is from
bool snote_nick(const Buffer* b, const std::string& w);            // w is a nick one of the tab's notices is about
std::string ctcp_version();  // as iSekur's: client, version, where it runs, a tagline and a link (CTCP VERSION and /sv)
std::string key_label(const std::string& spec);  // "M-Right" -> "Alt+→"
std::string key_problem(const std::string& spec);  // why a key can't be bound, or ""
struct KeyRow { std::string head, specs, desc, act; };  // a group's heading, or keys (space apart) with what they do; act: what /keys set takes ("" for a fixed one)
std::vector<KeyRow> key_rows(const std::map<std::string, std::string>& keymap);
std::pair<std::string, std::string> chord_split(const std::string& spec);

// ---- tui.cpp: one SSH terminal ---------------------------------------------
struct Tui {
    Core& c;
    std::shared_ptr<bool> alive = std::make_shared<bool>(true);  // what waits for an answer looks whether this console is still here
    int w = 80, h = 24;
    bool quit = false;
    explicit Tui(Core& core) : c(core), bells_seen(core.bells), exits_seen(core.exits) { c.screens++; }
    ~Tui();
    Tui(const Tui&) = delete;
    void resize(int cols, int rows);
    void input(const char* d, size_t n);  // keys, as the terminal sends them
    std::string render();                 // the escapes that bring its screen up to date, "" if it is
    static std::string enter(), leave();

private:
    std::vector<Cell> shown, g;
    std::string line, esc, saved, ret;
    size_t cur = 0, hist_at = 0;
    int hist_tab = 0;  // whose Buffer::sent hist_at counts in
    bool paste = false, stale = true, unfold = false;  // unfold: Alt+E, every event as its line
    long long bottom = -1;  // scrolled back: the line number at the bottom; -1: the newest
    int skip = 0, move = 0;  // how many of its rows are below the edge; rows to scroll at the next draw (up: > 0)
    int scr_buf = 0, page = 10;  // page: a screen of rows, less one
    unsigned seen = ~0u, tint_seen = 0;
    Saver saver;
    long long saver_at = 0;
    std::string clock;
    time_t clock_min = 0;  // the minute it shows
    std::vector<std::string> comp;
    size_t comp_at = 0, comp_start = 0;
    void key(uint32_t cp);
    void sequence(const std::string& s);
    std::string word_at(int x, int y) const;
    void enter_key();
    void complete();
    struct Sugg { std::string word, sep, val; bool last = false, info = false; std::vector<std::pair<size_t, size_t>> at = {}; bool bad = false; };  // last: no space after it; info: to read, not to pick; at: the marked fields of sep
    int suggest(std::vector<Sugg>& out) const;  // where in the line what they replace starts; -2: only something to read, -1: nothing
    size_t taken_to(size_t from, const std::string& w) const;
    std::array<int, 5> sugg_box = {};  // the list as drawn: x, y, x1, its rows, the first one shown
    int sugg_sel = -1;      // Up/Down's highlight in that list, -1 none; Enter or Tab puts it in the line
    bool browsing() const;  // the line is the history entry Up/Down brought back, unedited: no list then (Up/Down are history's)
    void sugg_take();
    bool mouse = false;              // reports on, as sent to the terminal
    int tabs_w = 0, tabs_from = 0, tabs_x = 0;  // the side tab list as drawn: its width, the first row shown, its first column
    std::vector<std::array<int, 4>> top_tabs;  // tab_bar_position top: each tab's columns (from, to), its place in bufs and its row
    int top_rows = 1;  // the tab bar's rows (up to 3: the tabs wrap, whole labels)
    unsigned bells_seen;                       // bell_notifications: c.bells when the bell last rang
    unsigned exits_seen;                       // /exit: c.exits when it opened
    std::vector<uint8_t> pass_dots;            // /lock: how many dots each typed key shows
    std::string lockp;                         // /lock: the password being typed in the box
    std::string cursor_was;                    // the cursor shape sent (cursor)
    bool c256 = false;                         // colors 256: as last drawn
    std::vector<std::string> pasted;           // paste_confirm: the lines waiting for y
    std::string lay(const char* k, const char* def) const;  // [general] k, else the theme's [layout] k
    std::vector<int> tab_rows;       // the tabs' places in bufs, row by row (a /fold hides some)
    long long anim_at = 0;           // typing_effect: the last frame
    void step(int d);
    // keys: the keymap's actions (Core::keymap), a two-key combo's first key while waiting for the second
    std::string chord, osc, flash;  // osc: a copy to send (OSC 52); flash: a word on the status line until the next key
    bool nicklist = true, topicbar = true, tabbar = true, mouse_off = false;
    bool bound(const std::string& spec);
    bool action(const std::string& a);
    void scroll(int d);
    int put(int x, int y, int x1, const std::string& s, Style st);
    void fill(int x, int y, int x1, Style st);
    void chat(int x, int y0, int x1, int y1, Buffer* b, bool focus);
    std::array<int, 4> pane = {};  // the other pane, as drawn (x, y, x1, y1): a click there focuses it
    void swap_panes();
    std::string flush(bool full);
    // the /plugin window
    int dlg = 0;                // 0 closed, 1 the list, 2 one plugin's settings, 3 /set's window
    size_t sel = 0;
    bool editing = false;
    std::string of, edit, said;
    std::vector<const Key*> keys() const;
    void dialog(const std::string& k);
    void run(const std::string& cmd);
    void draw_dialog(int& cx, int& cy);
    // /set alone, and /servers: every setting in a window; categories left, keys right, a search on top (as iSekur's)
    std::string scat, sq;       // the chosen category ("" All, "general/Look", "server.x"...); the search
    int sfocus = 1;             // 0 categories, 1 keys
    bool ssearch = false;       // "/" was typed: keys go to the search
    size_t stop = 0, sctop = 0; // first row and first category shown
    int sgeo[6] = {};           // as drawn: the window's x0, y0, its categories' width, the first list row, the list's height, 1 once drawn
    std::vector<int> sline;     // each shown line of the keys: its row, or -1 for a group heading
    long long sclick = 0;       // when a key was last clicked: a second click within 500 ms edits it
    // /keys alone (and Alt+K): every key in a window; Enter or a click learns a new one for the row (as iSekur's)
    std::vector<KeyRow> kr;
    int ksel = 0, ktop = 0, kbtn = 0;      // the row, the first shown, the learning box's button
    int kgeo[6] = {};                      // as drawn: x0, width, first list row, rows shown, the buttons' row, 1 once drawn
    std::vector<std::array<int, 2>> kbx;   // the buttons' columns
    std::string kact, kdesc, kmsg;         // learning: the action, what it does, what went wrong
    std::vector<std::string> kgot;         // the key (or two) pressed so far
    // right click on a tab or a nick (dlg 6): Core::tab_menu / nick_menu, as the webchat's; "?question\ncommands" asks Yes/No first
    struct Ctx { std::string head; std::vector<std::pair<std::string, std::string>> items; Buffer* buf = nullptr; int x = 0, y = 0, sel = 0, geo[4] = {}; bool ask = false; } cm;
    std::vector<std::string> nl_names;     // the nick list as drawn, top to bottom
    int nl_x0 = 0, nl_x1 = 0, nl_y0 = 0;   // its columns and its title row (nl_x1 == nl_x0: none)
    Buffer* tab_at(int x, int y) const;    // the tab under a click (1-based, as reported)
    void open_settings(bool servers);
    void ctx_open(int x, int y);
    void ctx_run(int i);
    void ctx_key(const std::string& k);
    void ctx_mouse(int bt, int x, int y);
    void draw_ctx();
    // /logs: the log browser (dlg 5), as iSekur's: networks, chats and days at the left, the day (or the search's hits) at the right
    struct LNode { int lvl; std::string net, name, day; int n; size_t file; };  // lvl 0 network, 1 chat, 2 day; n: what is under it
    std::vector<LogFile> lfiles;
    std::vector<LNode> lnodes;
    std::set<std::string> lopen;           // the unfolded ones: "net", "net\tchat"
    std::string lq;                        // the find line
    bool lsearch = false, levents = true;  // lq was run (Enter); joins, parts and modes shown
    int lfocus = 0, lsel = 0, lttop = 0;   // 0 the tree, 1 the text, 2 the find line
    std::vector<std::string> ltext, lwrap; // the day's (or the hits') rows; as wrapped for the width lwid
    int lwid = 0, ltop = 0, lgeo[6] = {};  // the first row shown; x0, tree width, body y, rows, text x, 1 once drawn
    std::string lnote;                     // a line under the text: what was found, or why not
    bool lcal = false;                     // the calendar of the chat picked, over the text
    int lcy = 0, lcm = 0, lcd = 0;         // its month and the day under the cursor
    std::string lcnet, lcname, lask, lmsg; // the calendar's chat; a delete waiting for y; the last answer
    LNode ldel{-1, "", "", "", 0, 0};      // what that delete takes (lvl -1: everything)
    void logs_cal();
    void logs_delete();
    void open_logs();
    void logs_tree();
    void logs_load();
    void logs_key(const std::string& k);
    void logs_mouse(int bt, int x, int y);
    void draw_logs(int& cx, int& cy);
    void open_keys();
    void keys_key(const std::string& k);
    void keys_mouse(int bt, int x, int y);
    void draw_keys(int& cx, int& cy);
    void settings_key(const std::string& k);
    void settings_mouse(int bt, int x, int y);
    void draw_settings(int& cx, int& cy);
    // /theme alone (dlg 7): the theme picker, as iSekur's: installed and the catalog's, moving previews, Enter keeps, Esc goes back
    struct ThemeRow { char kind; std::string name; };  // h a heading, n a note, i installed, a in the catalog only
    std::string tq, torig, tdel;          // the filter, the theme it had, the one an uninstall asks about
    int tsel = 0, ttop = 0, tgeo[5] = {}; // the row, the first shown; x0, width, first list row, rows shown, 1 once drawn
    long long tclick = 0;                 // a second click on a row within 500 ms is Enter
    void open_themes();
    std::vector<ThemeRow> theme_list(const ThemeCat& cat) const;
    void theme_find(const std::string& name);
    void theme_move(int at, int step);
    void theme_show(const std::string& name);  // on every screen, not kept
    void theme_key(const std::string& k);
    void theme_mouse(int bt, int x, int y);
    void draw_themes(int& cx, int& cy);
    // Ctrl+C's palette over the input line, as iSekur's: shows while the cursor is in the color code it put there
    // (\x03, \x03NN, \x03NN,BB). fg/bg -1: none; b/u/i go before the code. ponytail: no input-line selection to wrap here
    struct Pal {
        bool open = false, on_bg = false, b = false, u = false, i = false;
        int fg = -1, bg = -1, x0 = -1, y0 = 0;
        std::string seen;  // the code's digits as last read: typed ones move the highlight
    };
    Pal pal;
    bool pal_more = false;      // "More colors": the extended 16-98 shown too, kept for the next Ctrl+C
    size_t pal_code() const;    // where the \x03 the cursor is in the code of is, npos if none
    bool pal_on();              // shows (closed when the cursor left its code)
    void pal_open();
    void pal_put();             // the pick into the line
    bool pal_key(uint32_t k);   // false: not its key. Arrows, PgUp and PgDn come as PAL_LEFT..PAL_PGDN
    void pal_mouse(int x, int y);
    void draw_pal(int y);       // above row y
    enum : uint32_t { PAL_LEFT = 0x110000, PAL_RIGHT, PAL_UP, PAL_DOWN, PAL_PGUP, PAL_PGDN };
};
