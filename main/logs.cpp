// Chat logs, only to an SD card (Core::log_dir, set by the board while one is mounted). The files are iSekur's:
// <card>/logs/<network>/<name>.YYYY-MM-DD.log, so the full client's /logs reads a card put in a computer.
#include "irc.h"
#include <algorithm>
#include <cstring>
#include <dirent.h>
#include <sys/stat.h>

static std::string safe_name(const std::string& n) {  // a name as a file name, also on FAT
    std::string o = irc_lower(n);
    for (auto& ch : o) if ((unsigned char)ch < 0x20 || strchr("/\\:*?\"<>|", ch)) ch = '_';
    if (o.empty() || o[0] == '.') o.insert(0, "_");
    return o.substr(0, 100);
}
static std::string log_fmt(const Line& l) {
    if (l.badge_kind == 'w') {  // a whois: a log row for each of its own, load_history puts them together again
        std::string o;
        for (auto& r : split(l.text, '\n')) o += log_fmt(Line{l.ts, l.kind, "", r});
        return o;
    }
    std::string who = l.kind == LK::MSG ? "<" + l.nick + "> " : l.kind == LK::ACTION ? "* " + l.nick + " " : l.kind == LK::NOTICE ? "-" + l.nick + "- " : "-!- ";
    std::string t = mirc_strip(l.text);
    for (auto& c : t) if (c == '\n' || c == '\r') c = ' ';
    return fmt_time(l.ts, "%Y-%m-%d %H:%M:%S") + " " + who + (l.e2e ? "\xf0\x9f\x94\x92 " : "") + t + "\n";
}

void Core::log_line(Buffer* b, const Line& l) {
    if (!on("general", "log")) return log_close(b);
    if (no_log || b->name[0] == '*' || log_dir.empty() || !b->srv || b->type == BT::STATUS || l.ts < 1700000000) return;  // ponytail: lines from before the clock was set aren't logged
    std::string dir = log_dir + "/" + safe_name(b->srv->name);
    std::string path = dir + "/" + safe_name(b->name) + "." + fmt_time(l.ts, "%Y-%m-%d") + ".log";
    time_t now = time(nullptr);
    if (Day d = day_of(now); path != b->log_file && day_of(l.ts).end == d.end) {  // its "---" lines are for whoever reads the file: one opened and never closed is a crash. An older day's line (a replay) opens nothing
        log_close(b);
        b->log_file = path, b->log_end = d.end;
        log_q[path] += "--- Log opened " + fmt_time(now, "%Y-%m-%d %H:%M:%S %z") + "\n";
    }
    log_q[path] += log_fmt(l);
}
void Core::log_close(Buffer* b) {
    if (b->log_file.empty()) return;
    if (!log_dir.empty()) log_q[b->log_file] += "--- Log closed " + fmt_time(std::min(time(nullptr), b->log_end), "%Y-%m-%d %H:%M:%S %z") + "\n";  // a day that's over: at its midnight
    b->log_file.clear();
}
void Core::log_flush() {  // once a second: each file opened once for what came
    if (log_q.empty()) return;
    auto q = std::move(log_q);
    log_q.clear();
    if (log_dir.empty()) return;
    mkdir(log_dir.c_str(), 0700);
    for (auto& [path, text] : q) {
        mkdir(path.substr(0, path.rfind('/')).c_str(), 0700);
        FILE* f = fopen(path.c_str(), "a");
        bool ok = f && fwrite(text.data(), 1, text.size(), f) == text.size();
        if (f && fclose(f)) ok = false;
        if (!ok) return card_gone("The SD card took no more: logging stops until it is back (full, or taken out?)");
    }
}
// log_keep: the files of days older than that go (each file is a day: name.YYYY-MM-DD.log)
void Core::log_prune() {
    int days = keep_days(opt("general", "log_keep"));
    if (days <= 0 || log_dir.empty() || !clock_ok) return;  // no clock: no telling what's old
    std::string cut = fmt_time(time(nullptr) - days * 86400LL, "%Y-%m-%d");
    int n = 0;
    for (auto& f : log_files()) if (f.day < cut && !remove(f.path.c_str())) n++;
    if (n) print(home, LK::INFO, "log_keep: " + std::to_string(n) + " log file" + (n > 1 ? "s" : "") + " older than " + std::to_string(days) + " days deleted");
}
void Core::card_in(const std::string& dir) {
    log_dir = dir, ver++;
    log_prune();
    if (on("general", "log")) print(home, LK::INFO, "SD card in: logging to it");
    if (cast) cast(web_theme());
}
void Core::card_gone(const std::string& why) {
    if (log_dir.empty()) return;
    log_dir.clear(), log_q.clear(), ver++;
    for (auto& b : bufs) b->log_file.clear();
    if (on("general", "log")) print(home, LK::ERROR, why);
    if (cast) cast(web_theme());
}

int Core::log_remove(const std::string& net, const std::string& name, const std::string& day) {
    auto gone = [&](const std::string& path) { for (auto& b : bufs) if (b->log_file == path) b->log_file.clear(); return true; };
    log_flush();  // what waits to be written goes first, so it isn't written into a hole
    int n = 0;
    for (auto& f : log_files())
        if ((net.empty() || f.net == net) && (name.empty() || f.name == name) && (day.empty() || f.day == day) && !remove(f.path.c_str()) && gone(f.path)) n++;
    return n;
}

// a tab opened again starts with the tail of its log, then a line saying where the log ends (as iSekur's log_history)
void Core::load_history(Buffer* b) {
    int n = atoi(opt("general", "log_history").c_str());
    if (n <= 0 || log_dir.empty() || !on("general", "log") || !b->srv || b->type == BT::STATUS || b->name[0] == '*') return;
    std::string dir = log_dir + "/" + safe_name(b->srv->name), pre = safe_name(b->name) + ".";
    std::vector<std::string> days;
    if (DIR* d = opendir(dir.c_str())) {
        while (dirent* e = readdir(d)) {
            std::string f = e->d_name;  // name.YYYY-MM-DD.log
            if (f.size() == pre.size() + 14 && !f.compare(0, pre.size(), pre) && !f.compare(f.size() - 4, 4, ".log")) days.push_back(f);
        }
        closedir(d);
    }
    std::sort(days.begin(), days.end(), std::greater<std::string>());
    std::vector<Line> hist;
    for (size_t i = 0; i < days.size() && i < 3 && hist.size() < (size_t)n; i++) {  // newest day first, older ones in front until it is enough
        auto rows = log_read(dir + "/" + days[i], nullptr);
        hist.insert(hist.begin(), rows.begin(), rows.end());
    }
    if (hist.empty()) return;
    if (hist.size() > (size_t)n) hist.erase(hist.begin(), hist.end() - n);
    std::string me = irc_lower(b->srv->nick);
    auto info = [&](size_t i, const char* pre) { return i < hist.size() && hist[i].kind == LK::INFO && hist[i].text.rfind(pre, 0) == 0; };
    for (size_t i = 0; i < hist.size(); i++) {
        Line l = hist[i];
        if (info(i, "╭─ ")) {  // a whois, if all of it is there
            size_t e = i + 1;
            while (info(e, "│ ")) e++;
            if (info(e, "╰─")) {
                while (i < e) l.text += "\n" + hist[++i].text;
                l.badge_kind = 'w';
            }
        }
        l.self = irc_lower(l.nick) == me;
        // "[only you] ..." in a channel: still private to /reply. A typed one only makes an answer private too
        if (std::string t = mirc_strip(l.text); b->type == BT::CHANNEL && t.rfind("[only ", 0) == 0)
            if (size_t e = t.find("] "); e != std::string::npos) l.edit().whisper = t.substr(6, e - 6) == "you" ? l.nick : t.substr(6, e - 6);
        b->lines.push_back(l), b->added++;  // not add(): it must not be logged again
    }
    b->lines.push_back(Line{hist.back().ts, LK::INFO, "", "--- end of log history ---"}), b->added++;
}

// ---- reading them back: the webchat's Logs window -------------------------------------
std::vector<LogFile> Core::log_files() const {
    std::vector<LogFile> out;
    if (log_dir.empty()) return out;
    DIR* d = opendir(log_dir.c_str());
    if (!d) return out;
    while (dirent* e = readdir(d)) {
        std::string net = e->d_name, dir = log_dir + "/" + net;
        if (net[0] == '.') continue;
        DIR* d2 = opendir(dir.c_str());
        if (!d2) continue;
        while (dirent* f = readdir(d2)) {
            std::string n = f->d_name;  // name.YYYY-MM-DD.log
            if (n.size() < 16 || n.compare(n.size() - 4, 4, ".log") || n[n.size() - 15] != '.') continue;
            std::string day = n.substr(n.size() - 14, 10);
            if (day[4] != '-' || day[7] != '-' || !std::all_of(day.begin(), day.end(), [](char c) { return isdigit((unsigned char)c) || c == '-'; })) continue;
            struct stat st;
            std::string path = dir + "/" + n;
            if (stat(path.c_str(), &st) || !S_ISREG(st.st_mode)) continue;
            out.push_back({net, n.substr(0, n.size() - 15), day, path, (long long)st.st_size});
        }
        closedir(d2);
    }
    closedir(d);
    std::sort(out.begin(), out.end(), [](const LogFile& a, const LogFile& b) { return a.net != b.net ? a.net < b.net : a.name != b.name ? a.name < b.name : a.day > b.day; });
    return out;
}
static bool parse_line(const std::string& s, Line& l) {  // one row of log_fmt back into a Line
    tm t{};
    if (s.size() < 21 || sscanf(s.c_str(), "%4d-%2d-%2d %2d:%2d:%2d", &t.tm_year, &t.tm_mon, &t.tm_mday, &t.tm_hour, &t.tm_min, &t.tm_sec) != 6) return false;
    t.tm_year -= 1900, t.tm_mon--, t.tm_isdst = -1;
    l = Line{mktime(&t), LK::INFO, "", ""};
    std::string r = s.substr(20);
    size_t e;
    if (r.rfind("-!- ", 0) == 0) {
        l.text = r.substr(4);
        auto has = [&](const char* x) { return l.text.find(x) != std::string::npos; };  // the event's kind, from its words
        l.kind = has(" has joined ") || l.text.rfind("You have joined", 0) == 0 ? LK::JOIN : has(" has left ") || has(" was kicked by ") ? LK::PART : has(" has quit") ? LK::QUIT
               : has(" is now known as ") ? LK::NICK : l.text.rfind("mode/", 0) == 0 ? LK::MODE : has(" changed the topic to") || l.text.rfind("Topic: ", 0) == 0 || l.text.rfind("Topic of ", 0) == 0 ? LK::TOPIC : has(" changed host to ") || has(" changed real name to ") ? LK::HOST : LK::INFO;
        if (l.kind >= LK::JOIN && l.kind <= LK::NICK) l.nick = l.text.substr(0, l.text.find(' '));
    } else if (r[0] == '<' && (e = r.find("> ")) != std::string::npos) l.kind = LK::MSG, l.nick = r.substr(1, e - 1), l.text = r.substr(e + 2);
    else if (r.rfind("* ", 0) == 0 && (e = r.find(' ', 2)) != std::string::npos) l.kind = LK::ACTION, l.nick = r.substr(2, e - 2), l.text = r.substr(e + 1);
    else if (r[0] == '-' && (e = r.find("- ", 1)) != std::string::npos) l.kind = LK::NOTICE, l.nick = r.substr(1, e - 1), l.text = r.substr(e + 2);
    else return false;
    return true;
}
bool log_event(const Line& l) { int k = fold_kind(l); return k >= 0 && k < 5; }  // joins, parts, quits, nicks, hosts and modes: hidden with the events. Not a kick
std::vector<Line> log_read(const std::string& path, bool* cut) {  // its last 256 KB
    std::vector<Line> out;
    FILE* f = fopen(path.c_str(), "r");
    if (!f) return out;
    fseek(f, 0, SEEK_END);
    long size = ftell(f), from = std::max(0L, size - (256L << 10));
    fseek(f, from, SEEK_SET);
    std::string data((size_t)(size - from), '\0');
    data.resize(fread(&data[0], 1, data.size(), f));
    fclose(f);
    size_t at = from ? std::min(data.find('\n'), data.size()) + 1 : 0;  // cut: not half a row
    if (cut) *cut = from > 0;
    while (at < data.size()) {
        size_t nl = std::min(data.find('\n', at), data.size());
        Line l;
        if (parse_line(data.substr(at, nl - at), l)) out.push_back(l);
        at = nl + 1;
    }
    return out;
}

std::vector<LogHit> Core::log_find(const std::string& net, const std::string& name, const std::string& q, bool events, bool* more) {
    auto files = log_files();
    std::vector<std::string> words;
    std::string nick;
    for (auto& w : split(q, ' ')) {
        std::string lw = irc_lower(w);
        if (lw.rfind("nick:", 0) == 0 || lw.rfind("from:", 0) == 0) nick = lw.substr(5);
        else if (!lw.empty()) words.push_back(lw);
    }
    std::vector<size_t> which;
    for (size_t i = 0; i < files.size(); i++) if (files[i].net == net && (name.empty() || files[i].name == name)) which.push_back(i);
    std::stable_sort(which.begin(), which.end(), [&](size_t a, size_t z) { return files[a].day > files[z].day; });
    std::vector<LogHit> out;
    bool over = false;
    size_t read = 0;
    for (size_t fi : which) {
        if (++read > 60 || over) { over = true; break; }  // ponytail: the newest 60 files; SD reads hold the lock
        auto v = log_read(files[fi].path, nullptr);
        for (size_t i = 0; i < v.size(); i++) {
            Line& l = v[i];
            if (!events && log_event(l)) continue;
            if (!nick.empty() && irc_lower(l.nick) != nick) continue;
            std::string hay = irc_lower(l.nick + " " + mirc_strip(l.text));
            if (!std::all_of(words.begin(), words.end(), [&](const std::string& w) { return hay.find(w) != std::string::npos; })) continue;
            if (out.size() >= 500) { over = true; break; }
            out.push_back({files[fi].name, files[fi].day, i, l});
        }
    }
    if (more) *more = over;
    return out;
}
std::pair<std::string, std::string> Core::log_of(Buffer* b) {
    if (!b->srv) return {};
    return {safe_name(b->srv->name), b->type == BT::STATUS ? "" : safe_name(b->name)};
}
std::string Core::log_show(const Line& l) {
    std::string who = l.kind == LK::MSG ? "<" + l.nick + "> " : l.kind == LK::ACTION ? "* " + l.nick + " " : l.kind == LK::NOTICE ? "-" + l.nick + "- " : "-!- ";
    std::string t = mirc_strip(l.text);
    for (auto& c : t) if (c == '\n' || c == '\r') c = ' ';
    return fmt_time(l.ts, "%H:%M:%S") + " " + who + (l.e2e ? "\xf0\x9f\x94\x92 " : "") + t;
}

std::vector<std::string> Core::web_logs(const std::string& t, std::map<std::string, std::string>& m, Buffer* b) {
    auto files = log_files();
    auto arr = [&](const std::vector<Line>& v, size_t from) { std::string o = "["; for (size_t i = from; i < v.size(); i++) o += (i > from ? "," : "") + web_line(v[i]); return o + "]"; };
    if (t == "logs") {
        std::string at = b->srv ? safe_name(b->srv->name) + (b->type == BT::STATUS ? "" : "\t" + safe_name(b->name)) : "";
        std::string o = "{\"t\":\"logs\",\"on\":" + std::string(on("general", "log") && !log_dir.empty() ? "1" : "0") + ",\"lock\":0,\"at\":" + json_str(at) + ",\"files\":[";
        for (auto& f : files) o += std::string(o.back() == '[' ? "" : ",") + "[" + json_str(f.net) + "," + json_str(f.name) + "," + json_str(f.day) + "," + std::to_string(f.size) + ",0]";
        return {o + "]}"};
    }
    if (t == "logread") {
        for (auto& f : files) {
            if (f.net != m["net"] || f.name != m["name"] || f.day != m["day"]) continue;
            bool cut = false;
            auto v = log_read(f.path, &cut);
            size_t from = v.size() > 2000 ? v.size() - 2000 : 0;  // ponytail: a day's last 2000 lines; page it if wanted
            return {"{\"t\":\"logread\",\"net\":" + json_str(f.net) + ",\"name\":" + json_str(f.name) + ",\"day\":" + json_str(f.day) + ",\"cur\":0,\"cut\":" + (cut || from ? "1" : "0") +
                    ",\"base\":" + std::to_string(from) + ",\"lines\":" + arr(v, from) + "}"};
        }
        return {};
    }
    if (t == "logrm") {  // a day, a channel's, a network's, or (net "") all
        bool net = !m["net"].empty(), name = net && !m["name"].empty();  // a name counts with its network, a day with its name
        int n = log_remove(m["net"], name ? m["name"] : "", name ? m["day"] : "");
        return {"{\"t\":\"logrm\",\"n\":" + std::to_string(n) + "}"};
    }
    bool more = false;
    std::string o;
    for (auto& h : log_find(m["net"], m["name"], m["q"], m["ev"] != "0", &more))
        o += std::string(o.empty() ? "" : ",") + "[" + json_str(h.name) + "," + json_str(h.day) + ",0," + std::to_string(h.at) + "," + web_line(h.line) + "]";
    return {"{\"t\":\"logfind\",\"q\":" + json_str(m["q"]) + ",\"more\":" + (more ? "1" : "0") + ",\"hits\":[" + o + "]}"};
}
