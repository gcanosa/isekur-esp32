// The keys, as the full iSekur's: its defaults, the [keys] section over them (action = key [key...], "default" in the
// list keeps the built-in ones too), /keys set|add|default, and the same keymap for the webchat.
#include "irc.h"
#include <algorithm>
#include <cstring>
#include <set>

// what /keys set takes: the terminal's actions, and the webchat's own (font_*, find_tab)
static const char* ACTS[] = {"next_tab", "prev_tab", "next_active", "mark_all_read", "next_server", "prev_server", "find_tab", "console", "other_pane", "close_tab",
                             "scroll_up", "scroll_down", "toggle_nicklist", "toggle_topic", "toggle_tabs", "toggle_mouse", "toggle_events",
                             "font_smaller", "font_bigger", "copy_input", "color_palette", "keys", "lock", "detach"};
static bool act_known(const std::string& a) {
    for (auto* x : ACTS) if (a == x) return true;
    for (int i = 1; i <= 10; i++) if (a == "tab_" + std::to_string(i)) return true;
    return false;
}

// '>' joins two keys; a '>' that is the key itself ("M->") comes after a '-', or ends the spec
std::pair<std::string, std::string> chord_split(const std::string& spec) {
    for (size_t i = 1; i + 1 < spec.size(); i++)
        if (spec[i] == '>' && spec[i - 1] != '-') return {spec.substr(0, i), spec.substr(i + 1)};
    return {spec, ""};
}

// a lone letter, Enter, Tab, arrows... typed on their own would stop typing: only as the second of two keys
std::string key_problem(const std::string& spec) {
    if (spec.empty() || spec.find(' ') != std::string::npos) return "that key can't be bound";
    auto [a, b] = chord_split(spec);
    bool mod = a.size() > 2 && a[1] == '-' && (a[0] == 'M' || a[0] == 'C' || a[0] == 'D');
    bool fkey = a.size() > 1 && a[0] == 'F' && a.find_first_not_of("0123456789", 1) == std::string::npos;
    if (!mod && !fkey && a != "PgUp" && a != "PgDn" && a != "Insert") return a + " can't be bound on its own: use it with Ctrl or Alt, or an F key";
    if (b == "Enter" || b == "Tab" || b == "Esc" || b == "Backspace") return b + " can't be the second key";
    if (!b.empty() && !chord_split(b).second.empty()) return "two keys at most";
    return "";
}

// "M-Right" -> "Alt+→", "C-b>d" -> "Ctrl+B then D"
std::string key_label(const std::string& spec) {
    auto one = [](std::string s) {
        std::string o;
        while (s.size() > 2 && s[1] == '-' && strchr("MCSD", s[0])) o += s[0] == 'M' ? "Alt+" : s[0] == 'C' ? "Ctrl+" : s[0] == 'S' ? "Shift+" : "Cmd+", s = s.substr(2);
        static const std::pair<const char*, const char*> N[] = {{"Right", "→"}, {"Left", "←"}, {"Up", "↑"}, {"Down", "↓"}, {" ", "Space"}};
        for (auto& [k, v] : N) if (s == k) return o + v;
        return o + (s.size() == 1 ? std::string(1, (char)toupper((unsigned char)s[0])) : s);
    };
    auto [a, b] = chord_split(spec);
    return one(a) + (b.empty() ? "" : " then " + one(b));
}

std::map<std::string, std::string> Core::keymap() const {
    std::map<std::string, std::string> k;
    for (int i = 1; i <= 9; i++) k["M-" + std::to_string(i)] = "tab_" + std::to_string(i);
    k["M-0"] = "console";
    k["M-Down"] = k["C-n"] = "next_tab";
    k["M-Up"] = k["C-p"] = "prev_tab";
    k["M-Right"] = k["M-f"] = k["C-x"] = k["M-x"] = "next_server";  // M-f, M-b: what Mac terminals send for Option+Right/Left
    k["M-Left"] = k["M-b"] = "prev_server";
    k["C-a"] = k["M-a"] = "next_active";
    k["C-r"] = k["M-r"] = k["D-r"] = "mark_all_read";
    k["C-w"] = k["M-w"] = "close_tab";
    k["M-c"] = "copy_input";
    k["PgUp"] = "scroll_up";
    k["PgDn"] = "scroll_down";
    k["C-l"] = k["M-l"] = k["F2"] = "toggle_nicklist";
    k["C-t"] = k["M-t"] = "toggle_topic";
    k["M-u"] = "toggle_tabs";
    k["F3"] = "toggle_mouse";
    k["M-e"] = "toggle_events";  // the board's own: eventshidemgr's runs, every line
    k["F6"] = k["M-o"] = "other_pane";
    k["F1"] = k["M-k"] = "keys";
    k["M-s"] = "lock";
    k["M-d"] = k["C-z"] = "detach";
    auto ks = cfg.find("keys");
    if (ks == cfg.end()) return k;
    std::set<std::string> replaced;
    for (auto& [act, specs] : ks->second) {
        auto l = split(specs, ' ');
        if (!l.empty() && std::find(l.begin(), l.end(), "default") == l.end()) replaced.insert(act);
    }
    for (auto it = k.begin(); it != k.end();) it = replaced.count(it->second) ? k.erase(it) : std::next(it);
    for (auto& [act, specs] : ks->second)
        for (auto& sp : split(specs, ' '))
            if (!sp.empty() && sp != "default") k[sp] = act;
    return k;
}

// the webchat's: its own defaults stay (Alt is the same key there), the [keys] section over them. off: the actions whose
// own keys replace the defaults, and quit, which the board doesn't have (/exit asks)
std::string Core::web_keys() const {
    std::string o = "{\"t\":\"keys\",\"map\":{", off = "\"quit\"";
    if (auto ks = cfg.find("keys"); ks != cfg.end())
        for (auto& [act, specs] : ks->second) {
            auto l = split(specs, ' ');
            if (!l.empty() && std::find(l.begin(), l.end(), "default") == l.end()) off += "," + json_str(act);
            for (auto& sp : l)
                if (!sp.empty() && sp != "default") o += std::string(o.back() == '{' ? "" : ",") + json_str(sp) + ":" + json_str(act);
        }
    return o + "},\"off\":[" + off + "]}";
}

// /keys: the list. /keys set <action> <key> replaces the action's keys, add keeps them too, default goes back to the
// built-in ones. The key is taken from the other actions that name it; a key and a two-key combo starting with it can't both stay
// the rows of the list, as iSekur's: groups, then each action with its keys
std::vector<KeyRow> key_rows(const std::map<std::string, std::string>& keymap) {
    static const std::pair<const char*, std::vector<std::pair<const char*, const char*>>> G[] = {
        {"Tabs", {{"next_tab", "next tab"}, {"prev_tab", "previous tab"}, {"next_active", "the busiest tab"}, {"mark_all_read", "mark every tab read"},
                  {"next_server", "next server or console tab"}, {"prev_server", "previous server or console tab"}, {"console", "the console (tab 0), and back"}, {"other_pane", "the other /split pane"}, {"close_tab", "close the tab"}}},
        {"View", {{"scroll_up", "scroll up half a page"}, {"scroll_down", "scroll down half a page"}, {"toggle_nicklist", "show or hide the nick list"},
                  {"toggle_topic", "show or hide the topic"}, {"toggle_tabs", "show or hide the tab list"}, {"toggle_mouse", "mouse on / off"},
                  {"toggle_events", "every join and part on its own line"}, {"keys", "this list"}}},
        {"Session", {{"lock", "lock the console and the webchat now (/lock)"}, {"detach", "leave; iSekur stays connected (/detach)"}}}};
    std::map<std::string, std::string> by;  // action -> its keys
    for (auto& [sp, act] : keymap) by[act] += (by[act].empty() ? "" : " ") + sp;
    std::vector<KeyRow> out;
    for (auto& [g, acts] : G) {
        out.push_back({g, "", "", ""});
        if (!strcmp(g, "Tabs")) {  // Alt+1..9 in one row; a tab_N bound elsewhere gets its own
            out.push_back({"", "M-1" "\xe2\x80\xa6" "9", "go to tab 1 to 9", ""});
            for (int i = 1; i <= 10; i++) {
                std::string t = "tab_" + std::to_string(i), own;
                for (auto& sp : split(by[t], ' ')) if (sp != "M-" + std::to_string(i)) own += (own.empty() ? "" : " ") + sp;
                if (!own.empty()) out.push_back({"", own, "go to tab " + std::to_string(i), t});
            }
        }
        for (auto& [a, d] : acts) out.push_back({"", by[a], d, a});  // one left without keys stays, to give it one
    }
    out.push_back({"Mouse", "", "", ""});  // not actions: fixed
    out.push_back({"", "Click", "a tab, a nick, a link; the wheel scrolls", ""});
    out.push_back({"Typing", "", "", ""});
    for (auto& r : std::vector<KeyRow>{
             {"", "Enter", "send the line", ""}, {"", "Tab", "complete nick, channel or command", ""}, {"", "Up Down", "earlier lines you typed", ""},
             {"", "Home End", "start / end of the line", ""}, {"", "C-Left C-Right", "start / end of the word", ""}, {"", "C-u C-k", "delete to start / end", ""}, {"", "M-Backspace", "delete the previous word", ""},
             {"", by["copy_input"], "copy the line", "copy_input"},
             {"", by["color_palette"].empty() ? "C-c" : "C-c " + by["color_palette"], "colors, bold, underline (palette)", "color_palette"},
             {"", "C-b C-o", "bold, reset", ""}, {"", "C-v C-] C-_", "reverse, italic, underline", ""}})
        out.push_back(r);
    return out;
}

void Core::keys_cmd(Buffer* b, std::string args) {
    std::vector<std::string> a;
    for (std::string w; !(w = word(args)).empty();) a.push_back(w);
    if (a.empty()) {
        for (auto& r : key_rows(keymap())) {
            if (!r.head.empty()) { print(b, LK::INFO, r.head); continue; }
            std::string keys;
            for (auto& sp : split(r.specs, ' ')) keys += (keys.empty() ? "" : " / ") + key_label(sp);
            print(b, LK::INFO, "  " + (keys.empty() ? "(no key)" : keys) + "  " + r.desc + (r.act.empty() ? "" : "  [" + r.act + "]"));
        }
        return print(b, LK::INFO, "Change one: /keys set|add <action> <key> (C-b, M-Right, F5; C-b>d for two keys) · /keys default <action>");
    }
    const std::string usage = "Usage: /keys set|add <action> <key> · /keys default <action>";
    std::string verb = a[0], act = a.size() > 1 ? a[1] : "", spec = a.size() > 2 ? a[2] : "";
    bool def = verb == "default";
    if ((!def && verb != "set" && verb != "add") || a.size() != (def ? 2u : 3u)) return print(b, LK::ERROR, usage);
    if (!act_known(act)) return print(b, LK::ERROR, "No action " + act + ": /keys lists them, in [brackets]");
    if (!def)
        if (std::string m = key_problem(spec); !m.empty()) return print(b, LK::ERROR, m);
    auto clash = [&](const std::string& o) {  // the same key, or one that is the other's first half
        auto x = chord_split(o), y = chord_split(spec);
        return o == spec || (x.first == y.first && x.second.empty() != y.second.empty());
    };
    auto without = [&](const std::string& list) {
        std::string out;
        for (auto& o : split(list, ' '))
            if (!o.empty() && (def || !clash(o))) out += (out.empty() ? "" : " ") + o;
        return out;
    };
    auto& keys = cfg["keys"];
    for (auto& [other, list] : keys)
        if (other != act) list = without(list);
    std::string v = verb == "set" ? spec : verb == "add" ? (keys.count(act) && !without(keys[act]).empty() ? without(keys[act]) : "default") + " " + spec : "";
    keys[act] = v;
    for (auto it = keys.begin(); it != keys.end();) it = it->second.empty() ? keys.erase(it) : std::next(it);  // none left: the defaults again
    save = true, ver++;
    if (cast) cast(web_keys());
    did("keys." + act + " = " + (v.empty() ? "(default)" : v) + "  (saved)");
}
