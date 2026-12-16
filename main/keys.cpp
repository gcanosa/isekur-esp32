// The keys, as the full iSekur's: its defaults, the [keys] section over them (action = key [key...], "default" in the
// list keeps the built-in ones too), /keys set|add|default, and the same keymap for the webchat.
#include "irc.h"
#include <algorithm>
#include <cstring>
#include <set>

// what /keys set takes: the terminal's actions, and the webchat's own (font_*, find_tab)
static const char* ACTS[] = {"next_tab", "prev_tab", "next_active", "mark_all_read", "next_server", "prev_server", "find_tab", "other_pane", "close_tab",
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
static std::string key_problem(const std::string& spec) {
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
    for (int i = 1; i <= 10; i++) k["M-" + std::to_string(i % 10)] = "tab_" + std::to_string(i);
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
void Core::keys_cmd(Buffer* b, std::string args) {
    std::vector<std::string> a;
    for (std::string w; !(w = word(args)).empty();) a.push_back(w);
    if (a.empty()) {
        static const std::pair<const char*, std::vector<std::pair<const char*, const char*>>> G[] = {
            {"Tabs", {{"next_tab", "next tab"}, {"prev_tab", "previous tab"}, {"next_active", "the busiest tab"}, {"mark_all_read", "mark every tab read"},
                      {"next_server", "next server or console tab"}, {"prev_server", "previous server or console tab"}, {"other_pane", "the other /split pane"}, {"close_tab", "close the tab"}}},
            {"View", {{"scroll_up", "scroll up half a page"}, {"scroll_down", "scroll down half a page"}, {"toggle_nicklist", "show or hide the nick list"},
                      {"toggle_topic", "show or hide the topic"}, {"toggle_tabs", "show or hide the tab list"}, {"toggle_mouse", "mouse on / off"},
                      {"toggle_events", "every join and part on its own line"}, {"copy_input", "copy the line"}, {"color_palette", "colors, bold, underline (a palette)"}, {"keys", "this list"}}},
            {"Session", {{"lock", "lock the console and the webchat now (/lock)"}, {"detach", "leave; iSekur stays connected (/detach)"}}}};
        std::map<std::string, std::string> by;  // action -> its keys
        for (auto& [sp, act] : keymap()) by[act] += (by[act].empty() ? "" : " / ") + key_label(sp);
        by["color_palette"] = "Ctrl+C" + (by["color_palette"].empty() ? "" : " / " + by["color_palette"]);  // Ctrl+C is the line's own, not in the keymap
        auto row = [&](const std::string& keys, const std::string& what, const std::string& act) {
            print(b, LK::INFO, "  " + (keys.empty() ? "(no key)" : keys) + "  " + what + (act.empty() ? "" : "  [" + act + "]"));
        };
        for (auto& [g, acts] : G) {
            print(b, LK::INFO, g);
            if (!strcmp(g, "Tabs")) {
                row("Alt+1…0", "go to tab 1 to 10", "");
                for (int i = 1; i <= 10; i++) {
                    std::string t = "tab_" + std::to_string(i), own;
                    for (auto& [sp, act] : keymap()) if (act == t && sp != "M-" + std::to_string(i % 10)) own += (own.empty() ? "" : " / ") + key_label(sp);
                    if (!own.empty()) row(own, "go to tab " + std::to_string(i), t);
                }
            }
            for (auto& [act, d] : acts) row(by[act], d, act);
        }
        print(b, LK::INFO, "Typing");
        for (auto* l : {"Enter: send · Tab: complete · Up / Down: what you typed before · Home / End, Ctrl+E: start, end of the line",
                        "Ctrl+U / Ctrl+K: delete to the start, the end · Alt+Backspace: the word before",
                        "Ctrl+C: colors, bold, underline (a palette; Esc closes it) · Ctrl+B Ctrl+O: bold, reset · Ctrl+V Ctrl+] Ctrl+_: reverse, italic, underline",
                        "The mouse: a click on a tab, the wheel scrolls; /set general.mouse off gives it back to the terminal"})
            print(b, LK::INFO, std::string("  ") + l);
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
    print(b, LK::INFO, "keys." + act + " = " + (v.empty() ? "(default)" : v) + "  (saved)");
}
