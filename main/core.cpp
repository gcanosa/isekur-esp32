// The IRC client: networks, tabs and commands. Everything here runs under Core::mu.
#include "irc.h"
#include <cmath>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

static const size_t MAX_SERVERS = 6;  // each has a task and a TLS session (both in PSRAM)
static const size_t MAX_SENDQ = 200;

const std::vector<CmdInfo> COMMANDS = {
    {"join", "#channel [key]", "Join a channel", "j"},
    {"part", "[#channel] [message]", "Leave a channel", "leave"},
    {"close", "", "Close this tab (leaves the channel)", "wc"},
    {"msg", "nick|#channel text", "Send a message", "m"},
    {"query", "nick [text]", "Open a private chat", "q"},
    {"me", "action", "Say what you do", ""},
    {"notice", "nick|#channel text", "Send a notice", ""},
    {"nick", "newnick", "Change your nick", ""},
    {"ghost", "", "Disconnect the old connection that has your nick", ""},
    {"topic", "[#channel] [text|-delete]", "Show or set the topic (-delete clears it)", "t"},
    {"names", "[#channel]", "List who is here", "n"},
    {"kick", "[#channel] nick [reason]", "Kick someone", "k"},
    {"ban", "[nick|mask ...]", "Ban a mask; alone, the ban list", ""},
    {"unban", "mask", "Lift a ban", ""},
    {"op", "nick ...", "Give operator status", ""},
    {"deop", "nick ...", "Take operator status", ""},
    {"voice", "nick ...", "Give voice", ""},
    {"devoice", "nick ...", "Take voice", ""},
    {"mode", "[target] modes", "Show or change modes", ""},
    {"invite", "nick [#channel]", "Invite someone", ""},
    {"whois", "nick", "Who someone is", "w"},
    {"whowas", "nick [count]", "Who had this nick", ""},
    {"e2e", "nick password | #channel password | off [nick|#channel]", "Encrypted chat with other iSekur users", ""},
    {"backup", "passphrase", "Settings, networks and passwords in one locked file (SD card, or https://<board>/backup.isebak)", ""},
    {"keys", "[set|add|default action [key]]", "Every key, and change them", ""},
    {"spoiler", "text", "Send text hidden black on black: a click shows it (/reveal in the console)", ""},
    {"reveal", "[nick]", "The newest spoiler here, in the clear, for you alone", ""},
    {"sv", "[-yes]", "Your iSekur version; -yes shows it off here", ""},
    {"statusbar", "[on|off] | item... [on|off]", "up, cpu, mem, temp, lag at the right of the console's status bar", ""},
    {"guide", "[next|prev|N|on|off]", "The first steps, a page at a time", ""},
    {"split", "[side|stack|auto] [N|name|off]", "Two tabs at once in the SSH console; Alt+O or a click switches", ""},
    {"unsplit", "", "Back to one tab at a time", ""},
    {"update", "[status | now | force | rollback | https://...bin]", "A new firmware from update.url or https://<board>/update, checked, with a way back", ""},
    {"restore", "passphrase [file.isebak]", "Put a backup back (this board's or iSekur's) and start again", ""},
    {"away", "[message]", "Mark yourself away; alone: back", ""},
    {"back", "", "No longer away", ""},
    {"raw", "line", "Send a line to the server as it is", "quote"},
    {"server", "host [port] [-tls] [-noverify] [-name name] [-nick nick] [-nocap] [-noconnect] | del name | rename old new", "Add a network and connect", ""},
    {"connect", "[name]", "Connect to a network", ""},
    {"disconnect", "[name]", "Disconnect from a network", ""},
    {"reconnect", "[name]", "Connect again", ""},
    {"autojoin", "[add|del [#channel [key]]] | snap [here] | auto [on|off]", "The channels joined at every connect (kept in the settings)", ""},
    {"set", "[section.key [value]]", "Show or change a setting (\"\" clears it)", ""},
    {"theme", "[name] | available | install name | update [name] | remove name", "Show or change the theme; more from the community catalog", ""},
    {"clear", "", "Empty this tab", ""},
    {"screensaver", "[matrix|particles|stars|random]", "Start a screensaver; any key ends it", ""},
    {"twilight", "[preview | off [minutes] | auto | 1000..6500]", "Warmer colors at night", ""},
    {"awaylog", "[clear]", "What came for you while you were away (awaylog plugin)", ""},
    {"seen", "nick", "When and where a nick was last seen (seen plugin)", ""},
    {"remind", "[10m|1h30m|18:30 text | del n]", "A reminder in the tab you're in (remind plugin); alone: the list", ""},
    {"pmguard", "[allow|deny|show|drop nick | allowed]", "Private messages held from people not let through (pmguard plugin)", ""},
    {"pasteguard", "send|retry", "A paste whose upload failed: send it as it is, or try again (pasteguard plugin)", ""},
    {"push", "test", "Send a test push to your phone (push plugin)", ""},
    {"plugin", "[name [args]] | enable|disable name | set name key [value]", "Autoaway, previews, screensaver, twilight: on, off, their settings", "plugins"},
    {"log", "[on|off]", "Log channels and private chats to the SD card", ""},
    {"logs", "", "Browse and search the logs", ""},
    {"upload", "<file on the SD card>", "Send a file from the SD card to the file host (dropzone plugin)", ""},
    {"web", "[status|start|stop|restart|app]", "The webchat: how it is, start, stop, restart it; app: install it as an app", ""},
    {"bnc", "[status|start|stop|restart|password]", "The bouncer: who is on, start, stop, restart it, its own password", ""},
    {"login", "user password | keys [del N | clear]", "The login for SSH and the webchat; keys: SSH keys that need no password", "passwd"},
    {"wifi", "scan | \"network\" [\"password\"]", "The Wi-Fi: alone, where the board is; scan lists the networks", ""},
    {"status", "", "The board: address, memory, uptime", ""},
    {"reboot", "", "Restart the board", ""},
    {"restart", "[message]", "Leave every network, then restart the board", ""},
    {"exit", "[message]", "Leave every network and close the SSH consoles (the board stays on)", ""},
    {"lock", "[on|off]", "Lock the console and the webchat with a password; on sets it, off stops", ""},
    {"save", "", "Write the settings to flash now", ""},
    {"reload", "", "Read the settings from flash again", ""},
    {"checkconf", "", "List the settings' problems", ""},
    {"detach", "", "Close this terminal; iSekur stays connected (Alt+D)", ""},
    {"quit", "[message]", "Disconnect from every network", ""},
    {"servers", "", "Your networks and how they are", ""},
    {"list", "[*mask*] | sort name|users | filter [text]", "The network's channels, in a table of their own (*channels)", ""},
    {"perform", "[add <command> | set N <command> | del N | move N M | preset <name>]", "Commands run when this network connects (before autojoin)", ""},
    {"autoconnect", "[on|off]", "Connect this network when the board starts", ""},
    {"cycle", "", "Leave this channel and join it again", ""},
    {"setname", "real name", "Change your real name without reconnecting", ""},
    {"avatar", "[https://address|off|nick]", "Your picture, for the people whose client shows them", ""},
    {"ctcp", "nick VERSION|PING|TIME|... [args]", "Send a CTCP request", ""},
    {"ignore", "[-pcntidjkx] [-w] [-r] [-u time] [nick|mask [0-9]]", "Ignore someone on this network (-w: on all; p private c channel n notice t CTCP i invite j joins and parts k colors x exception); alone, the list", ""},
    {"unignore", "[-w] nick|mask", "Stop ignoring", ""},
    {"hilight", "[add|del word]", "Words that light up besides your nick, on this network", ""},
    {"notify", "[add|del nick [nick...]]", "Be told when a nick comes online or goes", ""},
    {"mute", "[on|off]", "Nothing in this tab lights up", ""},
    {"quiet", "[off|smart|all|on]", "Hide joins, parts, quits and mode changes in this tab", ""},
    {"alias", "[name [/command && /command]] | del name", "Your own commands ($1..$9, $1-, $*, $nick, $channel, $server)", ""},
    {"grep", "[-all] text", "Search the lines in this tab (-all: every tab)", ""},
    {"win", "N", "Go to tab N", ""},
    {"markall", "", "Mark every tab read", ""},
    {"move", "N", "Move this tab to place N", ""},
    {"rawlog", "", "Every line to and from the server in a tab", ""},
    {"halfop", "nick ...", "Give halfop", ""},
    {"dehalfop", "nick ...", "Take halfop", ""},
    {"kickban", "nick [reason]", "Ban and kick", "kb"},
    {"tempban", "nick minutes [reason]", "Ban and kick, unbanned after some minutes", ""},
    {"bans", "[b|e|I|q]", "The channel's ban list (e exceptions, I invite exceptions, q quiets)", ""},
    {"massop", "", "Op everyone here", ""},
    {"massdeop", "", "Deop everyone but you", ""},
    {"massvoice", "", "Voice everyone here", ""},
    {"massdevoice", "", "Take voice from everyone", ""},
    {"masskick", "[-yes] [reason]", "Kick everyone who isn't an op or halfop", ""},
    {"lockdown", "", "Lock the channel: +mntsi", ""},
    {"unlock", "", "Lift /lockdown", ""},
    {"topicrotate", "minutes topic | topic ... | off", "Change the topic on a timer", ""},
    {"chanstats", "", "Users, ops, voices, modes and topic", ""},
    {"about", "", "About iSekur", ""},
    {"bug", "", "How to report a bug", ""},
    {"reply", "[nick] text", "Answer the last message here (or that nick's)", ""},
    {"react", "emoji [nick]", "React to the last message here (or that nick's)", ""},
    {"redact", "[reason]", "Delete your last message here", ""},
    {"certfp", "", "The board's client certificate, for CertFP and SASL EXTERNAL", ""},
    {"auth", "", "Log in with SASL now", ""},
    {"register", "[email]", "Register your nick as an account on this server", ""},
    {"verify", "account code", "Finish a /register with the emailed code", ""},
    {"oper", "user [password]", "Log in as an IRC operator (no password: asked for, hidden)", ""},
    {"umode", "[modes]", "Show or change your own user modes", ""},
    {"tabstats", "[-yes]", "Count your tabs; -yes says it here", ""},
    {"fold", "", "Hide or show a network's channels, or the console's tabs, in the tab list", ""},
    {"typing", "[on|off]", "Other people's messages type themselves out", ""},
    {"kill", "nick reason", "Disconnect a user from the network (IRC operators)", ""},
    {"gline", "mask [duration] reason", "Ban a user@host from the whole network", "kline zline"},
    {"rehash", "", "Reload the server's configuration", ""},
    {"sajoin", "nick #channel", "Force a user into a channel", "sapart sanick samode"},
    {"wallops", "message", "Message every user with +w (and the opers)", "globops locops"},
    {"chghost", "nick host", "Change a user's host", "chgident sethost"},
    {"sysinfo", "[host|os|cpu|load|uptime|memory|flash|sd|wifi|temp ...] [-say]", "The board on one line; -say sends it to this chat", ""},
    {"help", "[command]", "This list", "h"},
};

static const char ONOFF[] = "on off";
const std::vector<Key> KEYS = {
    {"general", "nick", "isekur", nullptr, false, "You"},
    {"general", "send_typing", "on", ONOFF, false, "You", "tell others when you are typing (+typing, where the server takes it)"},
    {"general", "altnick", "", nullptr, false, "You"},
    {"general", "keep_nick", "on", ONOFF, false, "You", "your nick was in use when you connected: take it back once it's free. /ghost doesn't wait"},
    {"general", "user", "", nullptr, false, "You"},
    {"general", "realname", "iSekur user", nullptr, false, "You"},
    {"general", "quit_message", "iSekur IRC: v" ISEKUR_VERSION, nullptr, false, "You"},
    {"general", "part_message", "iSekur IRC: v" ISEKUR_VERSION, nullptr, false, "You", "said as you leave a channel (/part's own message wins)"},
    {"general", "ctcp_version", "on", ONOFF, false, "You", "answer a CTCP VERSION (iSekur and the board)"},
    {"general", "ctcp_time", "on", ONOFF, false, "You", "answer a CTCP TIME"},
    {"general", "ctcp_ping", "on", ONOFF, false, "You", "answer a CTCP PING"},
    {"general", "own_nick_color", "on", ONOFF, false, "Look", "your nick in a color none of the others has (made from the theme's); off: the theme's msg_self"},
    {"general", "input_prompt", "on", ONOFF, false, "Look", "what stands left of the input line: the tab's name, or the theme's own; off: nothing. In the webchat the empty line's hint says it instead, unless the theme has its own or looks like a terminal client"},
    {"general", "timestamp_align", "left", "left right", false, "Look", "the time at the left, or at the right edge of the chat (console and webchat)"},
    {"general", "typing_effect", "off", ONOFF, false, "Look", "other people's messages type themselves out, letter by letter (/typing)"},
    {"general", "avatars", "on", ONOFF, false, "Look", "the pictures of the people you chat with, in the webchat, on servers that have them (IRCv3 metadata). Your browser loads each from the site its owner chose, which sees your address; off asks for none and takes yours away"},
    {"general", "avatar_url", "", nullptr, false, "Look", "your picture: an https:// address of a square one, {size} in it becomes the pixels wanted (/avatar sets it per network); off: none"},
    {"general", "web_font", "theme", "theme mono sans serif classic terminal humanist", false, "Webchat", "the webchat's font: the theme's, or one of these"},
    {"general", "web_font_size", "", nullptr, false, "Webchat", "the webchat's text size in px (empty: the theme's, else 16; Alt+[ and Alt+] there)"},
    {"general", "web_tree_lines", "off", ONOFF, false, "Webchat", "faint lines join the webchat's channels to their network"},
    {"general", "web_tree_autohide", "off", ONOFF, false, "Webchat", "the webchat's tab list hides, and slides out at the left edge"},
    {"general", "web_tree_width", "248", nullptr, false, "Webchat", "the webchat's tab list width in px, 120 to 600"},
    {"general", "web_tab_icons", "on", ONOFF, false, "Webchat", "an icon for each tab of the webchat's list: networks, channels, private chats, iSekur's own tabs; off: the #, [console] and a dot for a network"},
    {"general", "web_unread_badge", "on", ONOFF, false, "Webchat", "off: no count of unread messages beside the webchat's tabs"},
    {"general", "web_compact", "off", ONOFF, false, "Webchat", "on: the webchat's lines and lists closer together, the time and nick on every line"},
    {"general", "mobile_gestures", "on", ONOFF, false, "Webchat", "the webchat on a phone: swipe sideways over the chat for the next or previous tab, over the top bar for one with activity, over an open list to close it; off: none of these"},
    {"general", "web_nick_grouping", "on", ONOFF, false, "Webchat", "the webchat shows the nick once over someone's messages in a row; off: the time and nick on every line"},
    {"general", "tab_numbers", "on", ONOFF, false, "Console", "off: no numbers in the tab list, the console's and the webchat's (Alt+1..9 and /win still go by them, the console's status bar shows them)"},
    {"general", "nicklist_side", "right", "right left", false, "Console", "the console's user list: at the right of the chat, or the left"},
    {"general", "hilight_window", "on", ONOFF, false, "Chat", "a copy of every line that lights up, in the first tab (what did I miss)"},
    {"general", "activity", "all", "all messages highlights", false, "Chat", "which lines mark a tab: all (joins, parts, modes too), messages (and notices) or highlights (your nick, hilight words, private messages); the lines still show, a kick of you always marks"},
    {"general", "snotice_format", "on", ONOFF, false, "Chat", "the *snotices tab (server notices to IRC operators) in the theme's colors, with bold and italics; off: plain text. Its right click menu switches it"},
    {"general", "rejoin_on_kick", "off", ONOFF, false, "Channels", "join a channel again right after a kick (with its autojoin key)"},
    {"general", "invite_join", "off", ONOFF, false, "Channels", "join a channel you are invited to (not from someone you ignore)"},
    {"general", "join_filter", "off", "off smart all", false, "Channels", "what a new channel tab does with joins, parts and the rest: show them, smart (only of who spoke lately), all hidden (/quiet)"},
    {"general", "sasl_fail_disconnect", "off", ONOFF, false, "Login", "a failed SASL login disconnects (no reconnect until /connect) instead of going on logged out"},
    {"general", "pre_away", "off", ONOFF, false, "Login", "connecting while nobody is attached: away from the start (draft/pre-away), back when someone attaches"},
    {"general", "check_updates", "on", ONOFF, false, "Updates", "once a day, <update.url>.version: a newer release is said in the first tab, /about and the webchat"},
    {"general", "theme", "default", "theme", false, "Look"},
    {"general", "timestamp", "", nullptr, false, "Look"},
    {"general", "timezone", "UTC", nullptr, false, "Look", "a city as Europe/Berlin or Berlin, or a POSIX rule"},
    {"general", "scrollback", "300", nullptr, false, "Look"},
    {"general", "ntp_server", "pool.ntp.org", nullptr, false, "Board"},
    {"general", "autojoin_sync", "on", ONOFF, false, "Channels", "a channel you join goes in the network's autojoin, one you /part or /close comes out"},
    {"general", "show_guide", "on", ONOFF, false, "Console", "the first steps (/guide) open at the first start, while no network is set"},
    {"general", "statusbar", "", nullptr, false, "Console", "what the status bar shows at its right: up cpu mem temp lag (/statusbar)"},
    {"general", "mouse", "on", ONOFF, false, "Console", "the mouse in the SSH console: a click opens a tab, the wheel scrolls (Shift+drag still selects text)"},
    {"general", "tab_bar_position", "top", "left right top", false, "Console", "the console's tabs: a list down the left or right, or a row at the top"},
    {"general", "tab_bar_width", "", nullptr, false, "Console", "the console's side tab list width, 10 to 60 columns (empty: the theme's, 20)"},
    {"general", "nicklist_width", "", nullptr, false, "Console", "the console's user list width, 8 to 40 columns (empty: the theme's, 18)"},
    {"general", "nick_width", "", nullptr, false, "Console", "the console's nick column, 0 to 20; longer nicks are cut (empty: the theme's, 12; 0: no column, mIRC style)"},
    {"general", "colors", "truecolor", "truecolor 256", false, "Console", "256 for a terminal without 24-bit color (the colors come out wrong or plain)"},
    {"general", "cursor", "blink", "blink block off", false, "Console", "the console's text cursor: blinking, a steady block, or none"},
    {"general", "complete_suffix", ":", nullptr, false, "Console", "Tab on a nick at the start of a line adds this and a space: \"bob: hi\"; off: just \"bob hi\""},
    {"general", "paste_confirm", "5", nullptr, false, "Console", "a paste of more lines than this asks first (y sends); 0: never asks. Each line goes as a message"},
    {"general", "bell_notifications", "on", ONOFF, false, "Console", "ring the terminal's bell for private messages, mentions of your nick and invites"},
    {"general", "e2e_effect", "on", ONOFF, false, "Console", "/e2e lines (de)crypt themselves on screen for half a second"},
    {"general", "cpu_levels", "50 75 90", nullptr, false, "Console", "/statusbar cpu turns yellow, orange, red at these percents"},
    {"general", "mem_levels", "70 85 95", nullptr, false, "Console", "/statusbar mem (internal RAM in use) turns yellow, orange, red at these percents"},
    {"general", "banner_mono", "off", ONOFF, false, "Console", "the iSekur banner in the first tab in white and gray instead of colors (at the next start)"},
    {"general", "timestamp_hover", "off", "off web", false, "Webchat", "web: the time hides in the webchat, it fades in under the mouse"},
    {"general", "lock_idle", "0", nullptr, false, "Security", "minutes without a key before the console and the webchat lock (/lock sets the password); 0 never"},
    {"general", "theme_url", "https://raw.githubusercontent.com/gcanosa/isekur-themes/main/", nullptr, false, "Look", "the theme catalog /theme available and /theme install read (index.json and themes/)"},
    {"general", "log_history", "100", nullptr, false, "Logs", "lines of the log a tab you open starts with (0: none); needs log on and the card in"},
    {"general", "log", "off", ONOFF, false, "Logs", "channels and private chats to the SD card, only while one is in"},
    {"general", "log_keep", "0", nullptr, false, "Logs", "delete the logs of days older than this: 30 (days), 30d, 2w, 6m, 1y; 0 keeps all (a file a day, always)"},
    {"sd", "pins", "", nullptr, false, "Board", "the card's GPIOs: clk,mosi,miso,cs (an SPI module) or clk,cmd,d0 (the SD bus)"},
    {"general", "power_save", "off", ONOFF, false, "Board", "on: the CPU slows to 80 MHz when idle and the Wi-Fi sleeps between beacons: less power and heat, replies up to a few tenths of a second later"},
    {"bnc", "enabled", "off", ONOFF, false, "Bouncer", "on: IRC clients (HexChat, irssi, a phone app) connect to the board, TLS on bnc.port, as PASS user/network:password"},
    {"bnc", "port", "6697", nullptr, false, "Bouncer", "the bouncer's port (TLS only)"},
    {"bnc", "replay", "50", nullptr, false, "Bouncer", "lines of each chat a client gets when it connects, 0 to 500"},
    {"bnc", "ignore", "on", ONOFF, false, "Bouncer", "people you /ignore are ignored for the clients too; off: they get their messages"},
    {"bnc", "motd", "", nullptr, false, "Bouncer", "the message of the day a client gets as it logs in; | starts a new line"},
    {"web", "enabled", "on", ONOFF, false, "Webchat"},
    {"web", "port", "443", nullptr, false, "Webchat", "the webchat's port (https); it moves at once"},
    {"ssh", "port", "22", nullptr, false, "SSH", "SSH's port; it moves at the next restart (/reboot)"},
    {"wifi", "network", "", "wifi", false, "Wi-Fi", "the network the board is on: pick (scan) to look around, then one to join it (its password is asked)"},
    {"wifi", "setup_ap", "on", ONOFF, false, "Wi-Fi", "the setup network (iSekur-XXXX) opens while no Wi-Fi is saved; on: also when it is lost for 2 minutes"},
    {"wifi", "ap_password", "", nullptr, true, "Wi-Fi", "the setup network's password, 8 to 63 characters; empty: an open network"},
    {"autoaway", "enabled", "off", ONOFF, false, "Away by itself when nobody is attached"},
    {"autoaway", "idle", "0", nullptr, false, "Away by itself when nobody is attached", "minutes without a key; 0: only when nothing is attached"},
    {"autoaway", "grace", "30", nullptr, false, "Away by itself when nobody is attached", "seconds with nothing attached before going away"},
    {"autoaway", "message", "Not here right now", nullptr, false, "Away by itself when nobody is attached", "the away message"},
    {"autoaway", "mouse", "off", ONOFF, false, "Away by itself when nobody is attached", "moving the mouse keeps you from going away too, not only typing, clicking and scrolling"},
    {"autoaway", "announce_away", "off", ONOFF, false, "Away by itself when nobody is attached", "say \"/me is away: <message>\" in your channels (many dislike it)"},
    {"autoaway", "announce_back", "off", ONOFF, false, "Away by itself when nobody is attached", "say \"/me is back\" in your channels when you return"},
    {"preview", "enabled", "off", ONOFF, false, "A card under links"},
    {"preview", "links", "on", ONOFF, false, "A card under links", "a card with the page's title, description and picture"},
    {"preview", "images", "on", ONOFF, false, "A card under links", "pictures: image links and the cards' pictures (your browser loads them from their site)"},
    {"preview", "media", "on", ONOFF, false, "A card under links", "a player for audio and video links (nothing loads until you press play)"},
    {"preview", "max", "3", nullptr, false, "A card under links", "previews per message at most"},
    {"preview", "terminal", "on", ONOFF, false, "A card under links", "show the link cards in the terminal too, as text"},
    {"preview", "ignore", "", nullptr, false, "A card under links", "domains never previewed, separated by spaces (their sub-domains too)"},
    {"eventshidemgr", "enabled", "off", ONOFF, false, "Fold runs of joins and parts into one row"},
    {"eventshidemgr", "names", "off", ONOFF, false, "Fold runs of joins and parts into one row", "name who is in the row: 3 joined (a, b, +1)"},
    {"eventshidemgr", "joins", "on", ONOFF, false, "Fold runs of joins and parts into one row", "fold joins"},
    {"eventshidemgr", "leaves", "on", ONOFF, false, "Fold runs of joins and parts into one row", "fold parts and quits"},
    {"eventshidemgr", "nicks", "on", ONOFF, false, "Fold runs of joins and parts into one row", "fold nick changes"},
    {"eventshidemgr", "hosts", "off", ONOFF, false, "Fold runs of joins and parts into one row", "fold host and real name changes"},
    {"eventshidemgr", "modes", "off", ONOFF, false, "Fold runs of joins and parts into one row", "fold channel mode changes"},
    {"eventshidemgr", "kicks", "off", ONOFF, false, "Fold runs of joins and parts into one row", "fold kicks"},
    {"eventshidemgr", "topics", "off", ONOFF, false, "Fold runs of joins and parts into one row", "fold topic changes"},
    {"eventshidemgr", "quiet", "hide", "hide fold", false, "Fold runs of joins and parts into one row", "in a /quiet tab: hide shows nothing, as /quiet always did; fold keeps the summary rows there"},
    {"dropzone", "enabled", "off", ONOFF, false, "Files dropped on the webchat to a file host"},
    {"dropzone", "service", "litterbox uguu", nullptr, false, "Files dropped on the webchat to a file host", "hosts in order, the next if one says no: litterbox, uguu, catbox, or an https:// address of your own"},
    {"dropzone", "expire", "72h", "1h 12h 24h 72h", false, "Files dropped on the webchat to a file host", "litterbox: how long the link lasts"},
    {"dropzone", "action", "show", "show send", false, "Files dropped on the webchat to a file host", "show: the link only in your tab, to copy; send: said in the tab at once"},
    {"dropzone", "field", "file", nullptr, false, "Files dropped on the webchat to a file host", "your own address (an https:// one in service): the name of the form field the file goes in"},
    {"autosort", "enabled", "off", ONOFF, false, "Tabs in order"},
    {"awaylog", "enabled", "off", ONOFF, false, "Highlights and PMs kept while away"},
    {"awaylog", "show", "10", nullptr, false, "Highlights and PMs kept while away", "lines in the summary when you're back (the rest: /awaylog)"},
    {"awaylog", "keep", "200", nullptr, false, "Highlights and PMs kept while away", "lines kept at most while you're away"},
    {"awaylog", "detached", "on", ONOFF, false, "Highlights and PMs kept while away", "also while nothing is attached (no terminal, no webchat), not only while away"},
    {"seen", "enabled", "off", ONOFF, false, "Who was seen when"},
    {"seen", "reply", "off", ONOFF, false, "Who was seen when", "answer !seen nick in your channels (once every 10 seconds at most in each)"},
    {"seen", "max", "5000", nullptr, false, "Who was seen when", "nicks remembered, all networks together; the oldest go first (kept until a restart)"},
    {"remind", "enabled", "off", ONOFF, false, "Reminders"},
    {"pmguard", "enabled", "off", ONOFF, false, "Hold private messages from strangers"},
    {"pmguard", "channels", "off", ONOFF, false, "Hold private messages from strangers", "let through people who share a channel with you"},
    {"pmguard", "reply", "I don't take private messages from people I haven't added yet. Say hi in a channel first.", nullptr, false, "Hold private messages from strangers", "a notice sent once to whoever's held (off: none; an answer tells a spammer you're there)"},
    {"pmguard", "allowed", "", nullptr, false, "Hold private messages from strangers", "nicks let through, separated by spaces, where a network has no list of its own (server.<name>.pm_allowed)"},
    {"pasteguard", "enabled", "off", ONOFF, false, "A long paste becomes a link"},
    {"pasteguard", "lines", "3", nullptr, false, "A long paste becomes a link", "pastes of this many lines or more become a link; fewer are sent as they are"},
    {"pasteguard", "service", "https://paste.rs/", nullptr, false, "A long paste becomes a link", "a URL that takes a POST of the text and answers with the paste's URL"},
    {"push", "enabled", "off", ONOFF, false, "Highlights and PMs to your phone"},
    {"push", "service", "ntfy", "ntfy telegram", false, "Highlights and PMs to your phone", "ntfy or telegram"},
    {"push", "topic", "", nullptr, false, "Highlights and PMs to your phone", "ntfy topic: hard to guess, anyone who knows it reads your pushes"},
    {"push", "server", "https://ntfy.sh", nullptr, false, "Highlights and PMs to your phone", "ntfy server, if you run your own (https)"},
    {"push", "token", "", nullptr, true, "Highlights and PMs to your phone", "telegram bot token (from @BotFather)"},
    {"push", "chat", "", nullptr, false, "Highlights and PMs to your phone", "telegram chat id (yours: message the bot, then ask @userinfobot)"},
    {"push", "always", "off", ONOFF, false, "Highlights and PMs to your phone", "push even while you're here and attached"},
    {"push", "pms", "on", ONOFF, false, "Highlights and PMs to your phone", "push private messages"},
    {"push", "max", "10", nullptr, false, "Highlights and PMs to your phone", "pushes a minute at most (the rest are dropped)"},
    {"screensaver", "enabled", "off", ONOFF, false, "After a while without anyone"},
    {"screensaver", "idle", "10", nullptr, false, "After a while without anyone", "minutes without a key or the mouse; 0: only /screensaver"},
    {"screensaver", "saver", "random", "random matrix particles stars", false, "After a while without anyone", "which one"},
    {"screensaver", "lock", "off", ONOFF, false, "After a while without anyone", "waking asks for the lock password (the one /lock sets)"},
    {"screensaver", "on_lock", "on", ONOFF, false, "After a while without anyone", "locking the board (/lock, lock_idle) starts one behind the password box"},
    {"twilight", "enabled", "off", ONOFF, false, "Warmer colors at night"},
    {"twilight", "mode", "sun", "sun schedule always", false, "Warmer colors at night", "sun: sunset to sunrise at location; schedule: start to end"},
    {"twilight", "location", "", nullptr, false, "Warmer colors at night", "latitude,longitude as 52.52,13.40; worked out on the board"},
    {"twilight", "start", "21:00", nullptr, false, "Warmer colors at night", "schedule: night starts (in general.timezone)"},
    {"twilight", "end", "07:00", nullptr, false, "Warmer colors at night", "schedule: night ends"},
    {"twilight", "night", "3400", nullptr, false, "Warmer colors at night", "kelvin at night: 1000 very warm .. 6500 none"},
    {"twilight", "dim", "0", nullptr, false, "Warmer colors at night", "percent darker at night, 0..60"},
    {"twilight", "utc_offset", "", nullptr, false, "Warmer colors at night", "hours from UTC where you are (-3, 5.5) for schedule; empty: general.timezone"},
    {"twilight", "day", "6500", nullptr, false, "Warmer colors at night", "color temperature by day, in kelvin: 6500 leaves the colors alone"},
    {"twilight", "ramp", "60", nullptr, false, "Warmer colors at night", "minutes the change takes around sunset and sunrise (the middle is the sunset); 0: at once"},
    {"twilight", "fade", "60", nullptr, false, "Warmer colors at night", "seconds that switching it on or off or a change takes: never a jump (0 to 600)"},
    {"twilight", "where", "both", "both terminal web", false, "Warmer colors at night", "which screens are tinted"},
    {"twilight", "media", "on", ONOFF, false, "Warmer colors at night", "tint the webchat's pictures and videos too; off to see a picture's real colors"},
    {"update", "url", "https://github.com/gcanosa/isekur-esp32/releases/latest/download/isekur-esp32-n16r8.bin", nullptr, false, "Updates", "where /update gets the firmware: a release's isekur-esp32-n16r8.bin (its .sha256 beside it); by default this project's latest"},
    {"sysinfo", "parts", "host os cpu load uptime memory flash sd wifi temp", nullptr, false, "/sysinfo", "what it shows, in this order"},
    {"sysinfo", "separator", " | ", nullptr, false, "/sysinfo", "between the parts; in quotes to keep spaces: \" / \""},
    {"server", "host", "", nullptr, false, "Connection"},
    {"server", "port", "6667", nullptr, false, "Connection"},
    {"server", "tls", "false", "true false", false, "Connection"},
    {"server", "tls_verify", "true", "true false", false, "Connection"},
    {"server", "autoconnect", "true", "true false", false, "Connection"},
    {"server", "nick", "", nullptr, false, "Identity"},
    {"server", "keep_nick", "", ONOFF, false, "Identity", "this network's; empty: general's"},
    {"server", "sasl_user", "", nullptr, false, "Login"},
    {"server", "sasl_pass", "", nullptr, true, "Login"},
    {"server", "nickserv_pass", "", nullptr, true, "Login"},
    {"server", "password", "", nullptr, true, "Login"},
    {"server", "umodes", "", nullptr, false, "On connect"},
    {"server", "perform", "", nullptr, false, "On connect"},
    {"server", "autojoin", "", nullptr, false, "On connect"},
    {"server", "hilight_words", "", nullptr, false, "Chat", "words that light up besides your nick (/hilight)"},
    {"server", "cap", "on", ONOFF, false, "Connection", "ask for IRCv3 capabilities (CAP LS); off for a server that chokes on it (reconnect to apply)"},
    {"server", "auto_identify", "on", ONOFF, false, "Login", "log in by SASL and NickServ at connect; off: not by itself (perform can)"},
    {"server", "join_wait", "on", ONOFF, false, "On connect", "umodes with +x and a perform: the channels are joined once the hidden host is set (396), 10 s at most"},
    {"server", "encoding", "", nullptr, false, "Connection", "a legacy charset (iso-8859-1, iso-8859-2, iso-8859-9, iso-8859-15, windows-1250, windows-1251, windows-1252, koi8-r); empty: UTF-8"},
    {"server", "no_implicit_names", "off", ONOFF, false, "Chat", "join channels without their member list (IRCv3 no-implicit-names): it loads when you open the tab or /names; reconnect to apply"},
    {"server", "history_fetch", "50", nullptr, false, "Chat", "lines of chathistory a tab gets at join (0: none), where the server keeps them"},
    {"server", "sasl_mech", "auto", "auto plain scram external", false, "Login", "auto: SCRAM-SHA-256 where offered, else PLAIN, or the certificate (tls_cert on) where only EXTERNAL is; external: the board's client certificate"},
    {"server", "tls_cert", "off", "on off", false, "Login", "show the board's client certificate (CertFP, SASL EXTERNAL); /certfp"},
    {"server", "bouncer_of", "", nullptr, false, "Connection", "soju: the network this one came from"},
    {"server", "bouncer_netid", "", nullptr, false, "Connection", "soju: its network id"},
    {"server", "bouncer_passive", "off", ONOFF, false, "On connect", "on: this connection doesn't count as you being there, so the bouncer (pounce, iSekur's) still marks you away when your other clients are gone; reconnect to apply"},
    {"server", "bouncer_ignores", "off", ONOFF, false, "On connect", "soju, on: /ignore nick is kept by the bouncer, for all your clients there; masks, types and times stay here; reconnect to apply"},
    {"server", "notify", "", nullptr, false, "Chat", "nicks to tell you about (/notify)"},
    {"server", "ignore", "", nullptr, false, "Chat", "masks ignored here (/ignore)"},
    {"server", "mute", "", nullptr, false, "Chat", "muted tabs (/mute)"},
    {"server", "e2e_keys", "", nullptr, true, "On connect"},
    {"server", "pm_allowed", "", nullptr, false, "On connect", "pmguard: nicks let through here, separated by spaces (/pmguard edits it)"},
    {"server", "autojoin_sync", "", ONOFF, false, "Channels", "this network's; empty: general's"},
    {"server", "rejoin_on_kick", "", ONOFF, false, "Channels", "this network's; empty: general's"},
    {"server", "invite_join", "", ONOFF, false, "Channels", "this network's; empty: general's"},
    {"server", "join_filter", "", "off smart all", false, "Channels", "this network's; empty: general's"},
    {"server", "activity", "", "all messages highlights", false, "Chat", "this network's; empty: general's"},
    {"server", "hilight_window", "", ONOFF, false, "Chat", "this network's; empty: general's"},
    {"server", "sasl_fail_disconnect", "", ONOFF, false, "Login", "this network's; empty: general's"},
    {"server", "pre_away", "", ONOFF, false, "Login", "this network's; empty: general's"},
    {"server", "avatars", "", ONOFF, false, "Look", "off: no pictures of people from this network, and none of yours there; empty: general's"},
    {"server", "avatar_url", "", nullptr, false, "Look", "your picture on this network (/avatar); empty: general's"},
};
std::string key_show(const Key& k, const std::string& v) { return v.empty() ? v : k.secret ? "********" : !strcmp(k.key, "perform") ? perform_show(v) : v; }
const Key* key_info(const std::string& sec, const std::string& k) {
    // several times for each line and each screen, mostly for a key that isn't set: a binary search, the walk over all of them took 25 us
    static const std::vector<const Key*> sorted = [] {
        std::vector<const Key*> v;
        for (auto& i : KEYS) v.push_back(&i);
        std::stable_sort(v.begin(), v.end(), [](auto a, auto b) { int c = strcmp(a->key, b->key); return c ? c < 0 : strcmp(a->sec, b->sec) < 0; });
        return v;
    }();
    const char* s = sec.rfind("server.", 0) == 0 ? "server" : sec.c_str();
    auto order = [&](const Key* a) { int c = strcmp(a->key, k.c_str()); return c ? c : strcmp(a->sec, s); };
    auto it = std::partition_point(sorted.begin(), sorted.end(), [&](const Key* a) { return order(a) < 0; });
    return it != sorted.end() && !order(*it) ? *it : nullptr;
}
static bool name_ok(const std::string& n) {
    return !n.empty() && n.size() <= 32 && std::all_of(n.begin(), n.end(), [](unsigned char c) { return isalnum(c) || strchr("._-", c); });
}
// log_keep: 30, 30d, 2w, 6m, 1y as days; 0 keeps all; -1 not one
int keep_days(const std::string& v) {
    if (v.empty() || v.size() > 6 || !isdigit((unsigned char)v[0])) return -1;
    size_t i = v.find_first_not_of("0123456789");
    int n = atoi(v.c_str()), per = i == std::string::npos ? 1 : v.size() != i + 1 ? 0 : v[i] == 'd' ? 1 : v[i] == 'w' ? 7 : v[i] == 'm' ? 30 : v[i] == 'y' ? 365 : 0;
    return per && n <= 36500 / per ? n * per : -1;
}
static bool number(const std::string& v, long lo, long hi) {
    return !v.empty() && v.size() < 7 && std::all_of(v.begin(), v.end(), [](unsigned char c) { return isdigit(c); }) && atol(v.c_str()) >= lo && atol(v.c_str()) <= hi;
}

std::string Core::opt(const std::string& sec, const std::string& k) const {
    auto s = cfg.find(sec);
    if (s != cfg.end())
        if (auto v = s->second.find(k); v != s->second.end() && !v->second.empty()) return v->second;
    const Key* i = key_info(sec, k);
    return i ? i->def : "";
}

std::string Core::sopt(const Server* s, const std::string& k) const {
    if (s) if (std::string v = opt("server." + s->name, k); !v.empty()) return v;
    return opt("general", k);
}

void Core::ask(Buffer* b, const std::string& label, std::function<void(const std::string&)> done, bool hidden,
               const std::string& title, const std::vector<std::string>& info) {
    ask_buf = b, ask_label = label, ask_done = std::move(done), ask_web = from_web, ask_hidden = hidden, ask_title = title, ask_info = info;
    if (!from_web) for (auto& l : info) print(b, l[0] == '!' ? LK::ERROR : LK::INFO, l[0] == '!' ? l.substr(1) : l);  // the box shows them in the webchat
    print(b, LK::INFO, "Type the " + label + (hidden ? " (hidden, kept out of the history; an empty line cancels)" : " (an empty line cancels)"));
    changed(b);  // the webchat's input line turns into a password field
}

// iSekur's banner: the letters in the theme's nick colors, their shadow in the timestamp's
std::vector<std::string> Core::banner_lines(double shine) {
    std::vector<std::string> out;
    static const char* art[] = {"██╗███████╗███████╗██╗  ██╗██╗   ██╗██████╗ ", "██║██╔════╝██╔════╝██║ ██╔╝██║   ██║██╔══██╗",
                                "██║███████╗█████╗  █████╔╝ ██║   ██║██████╔╝", "██║╚════██║██╔══╝  ██╔═██╗ ██║   ██║██╔══██╗",
                                "██║███████║███████╗██║  ██╗╚██████╔╝██║  ██║", "╚═╝╚══════╝╚══════╝╚═╝  ╚═╝ ╚═════╝ ╚═╝  ╚═╝"};
    static const int ends[] = {3, 11, 19, 27, 36, 44};          // the column after each letter: I S E K U R
    auto code = [](RGB c) { char b[8]; if (c < 0) return std::string("\x0f"); snprintf(b, sizeof b, "\x04%06x", (unsigned)c & 0xffffff); return std::string(b); };
    auto lit = [](RGB c, double k) {  // c moved toward white by k (0..1)
        if (c < 0) c = 0xc0c0c0;
        auto up = [k](int v) { return v + (int)((255 - v) * k); };
        return (RGB)(up(c >> 16 & 255) << 16 | up(c >> 8 & 255) << 8 | up(c & 255));
    };
    std::vector<RGB> pals = theme.nicks.size() > 1 ? theme.nicks : std::vector<RGB>{0xff5555, 0xfc7f00, 0x00fc00, 0x00fcfc, 0x5f87ff, 0xff55ff};  // the theme's nick colors, else iSekur's, for a dark background
    RGB shade = theme.get("timestamp").fg;
    bool mono = on("general", "banner_mono");
    int y = 0;
    for (const char* row : art) {
        std::string s = row, line, cur;
        size_t i = 0;
        for (int col = 0, letter = 0; i < s.size(); col++) {
            while (letter < 5 && col >= ends[letter]) letter++;
            size_t at = i;
            uint32_t cp = utf8_next(s, i);
            RGB c = cp != 0x2588 ? shade : mono ? theme.get("default").fg : pals[(size_t)letter * pals.size() / 6];
            double k = 1 - std::abs(col + y - shine) / 4;  // the band leans: lower rows lag a column each
            if (k > 0 && cp != ' ') c = lit(c, k * (cp == 0x2588 ? 0.85 : 0.5));
            std::string want = cp == ' ' ? cur : code(c);
            if (want != cur) line += want, cur = want;
            line += s.substr(at, i - at);
        }
        out.push_back(line);
        y++;
    }
    return out;
}

// /about: the banner, then who and where. mIRC codes, so the webchat's dialog shows the same
std::vector<std::string> Core::about_lines(bool web, std::vector<int>* typed) {
    auto out = banner_lines();
    const std::string k = "\x03" "14";  // labels gray, values in the text color
    for (std::string l : {std::string(""),
                          std::string("\x02iSekur " ISEKUR_VERSION "\x02  the lite iSekur, on an ESP32-S3 with a built-in webchat"),
                          k + "multi-server \xc2\xb7 IRCv3 \xc2\xb7 TLS + SASL \xc2\xb7 E2E channels and queries \xc2\xb7 SSH, bouncer",
                          std::string(""),
                          k + "Author     \x0f" "Gerardo Canosa",
                          k + "Thanks     \x0f" "Koragg, PeGaSuS and Geronimo, for help, testing and feedback",
                          k + "Website    \x0f" "https://gcanosa.github.io/isekur-site/",
                          k + "Source     \x0f" "https://github.com/gcanosa/isekur-esp32",
                          k + "Download   \x0f" "https://github.com/gcanosa/isekur-esp32/releases/latest",
                          update_ver.empty() ? std::string("\x01") : k + "Update     \x0f\x02iSekur " + update_ver + " is out\x02  /update now",
                          k + "Bugs       \x0f" "/bug says how to report one",
                          k + "License    \x0f" "GPL-3.0-or-later: use it, change it, share it",
                          std::string(""),
                          k + "Sponsored  \x0f\x02" "irc.sekurnet.org\x02  the network iSekur calls home",
                          k + "Support    \x0f\x02" "#iSekur\x02 there: questions, bugs, ideas",
                          k + "           \x0f" "/server irc.sekurnet.org 6697 -tls -name sekurnet, then /join #iSekur",
                          std::string(""),
                          k + (web ? "/help lists the commands \xc2\xb7 Esc closes this" : "/help lists the commands \xc2\xb7 Ctrl+W closes this tab")})
        if (l != "\x01") out.push_back(l);  // \x01: no update line
    if (typed) {
        typed->clear();
        for (size_t i = 0; i < out.size(); i++)
            if (out[i].find("the lite iSekur, on") != std::string::npos || out[i].find("#iSekur\x02 there") != std::string::npos) typed->push_back((int)i);
    }
    return out;
}

// the visible length of mIRC-coded text, and its first n visible characters (the codes before them kept)
static size_t mirc_cut(const std::string& s, size_t n, std::string* out) {
    size_t vis = 0, i = 0;
    auto digits = [&](int max) { for (int d = 0; d < max && i < s.size() && isdigit((unsigned char)s[i]); d++) i++; };
    while (i < s.size()) {
        size_t at = i;
        unsigned char ch = s[i];
        if (ch == 0x03) { i++, digits(2); if (i + 1 < s.size() && s[i] == ',' && isdigit((unsigned char)s[i + 1])) i++, digits(2); }
        else if (ch == 0x04) i += std::min<size_t>(7, s.size() - i);
        else if (ch < 0x20) i++;
        else { if (out && vis >= n) break; utf8_next(s, i), vis++; }
        if (out) *out += s.substr(at, i - at);
    }
    return vis;
}

void Core::about_anim() {
    Buffer* a = find(nullptr, "*about");
    if (!a || a != active || !now_ms || a->lines.size() < 6 || a->lines.front().id != about_first) return;  // cleared, or scrolled off its start: other lines are there now
    long long now = now_ms();
    if (!about_typed.empty()) {  // the lines type themselves out in turn, ~30 a second, a ▌ cursor ahead
        long long t = now - about_t0 - 400;  // after the first sweep has started
        bool all = true;
        for (int idx : about_typed) {
            if (idx >= (int)a->lines.size() || idx >= (int)about_full.size()) continue;
            const std::string& full = about_full[idx];
            size_t len = mirc_cut(full, 0, nullptr), n = t <= 0 ? 0 : (size_t)(t / 33);
            std::string want;
            if (n >= len) want = full;
            else mirc_cut(full, n, &want), want += "\x0f\xe2\x96\x8c";
            if (a->lines[idx].text != want) a->lines[idx].text = want, ver++;
            if (n < len) { all = false; break; }  // the next line waits for this one
            t -= (long long)len * 33 + 300;
        }
        if (all) about_typed.clear();
    }
    long long ph = (now - about_t0) % 3500;  // the light crosses the logo every 3.5 s
    if (ph < 1200 || about_lit) {
        auto art = banner_lines(ph < 1200 ? -10 + ph / 1200.0 * 64 : -99);
        for (size_t i = 0; i < 6; i++) a->lines[i].text = art[i];
        about_lit = ph < 1200, ver++;
    }
}

void Core::init(const Ini& c) {
    cfg = c;
    cfg.erase("keepnick");  // the old plugin's: keep_nick does it now, and /set can't clear them
    if (!load_theme(opt("general", "theme"), theme)) load_theme("default", theme);
    locked = lock_on();  // /lock: the box first, before anything of the session shows
    active = home = open(nullptr, BT::STATUS, "cmd");
    for (auto& l : banner_lines()) print(home, LK::INFO, l);
    print(home, LK::INFO, "Welcome to iSekur v" ISEKUR_VERSION " on an ESP32-S3. /help lists commands.");
    print(home, LK::INFO, "\x03" "01,09" "\x02" " NEW HERE? " "\x0f" " Type " "\x03" "11" "\x02" "/guide" "\x0f" " for a quick tour of the first steps and features");
    bool none = std::none_of(cfg.begin(), cfg.end(), [](auto& x) { return x.first.rfind("server.", 0) == 0; });
    if (none && on("general", "show_guide")) guide_cmd(home, "1");  // the first start: the first steps are what you see
    std::vector<std::string> nets;  // the networks, in the order /move left them (store.order), the rest after
    for (auto& n : split(opt("store.order", "servers"), ',')) if (cfg.count("server." + n) && std::find(nets.begin(), nets.end(), n) == nets.end()) nets.push_back(n);
    for (auto& [sec, kv] : cfg)
        if (sec.rfind("server.", 0) == 0 && std::find(nets.begin(), nets.end(), sec.substr(7)) == nets.end()) nets.push_back(sec.substr(7));
    for (auto& n : nets)
        if (Server* s = add_server(n)) s->want = on("server." + n, "autoconnect") && !opt("server." + n, "host").empty();
    if (servers.empty()) print(home, LK::INFO, "No network yet: /server irc.example.org 6697 -tls -name example");
}

// ---- tabs --------------------------------------------------------------------
Buffer* Core::open(Server* s, BT t, const std::string& name) {
    if (t != BT::STATUS)
        if (Buffer* b = find(s, name)) return b;
    auto nb = std::make_unique<Buffer>();
    Buffer* b = nb.get();
    b->id = next_id++, b->type = t, b->name = name, b->srv = s;
    if (s) for (auto& w : split(opt("server." + s->name, "mute"), ' ')) b->muted |= !w.empty() && w == irc_lower(name);
    if (s && t == BT::CHANNEL) {  // join_filter: the default of /quiet; typing_effect quiets channels too
        std::string jf = sopt(s, "join_filter");
        b->quiet = jf == "all" ? 'a' : jf == "smart" ? 's' : 0;
        if (!b->quiet && on("general", "typing_effect")) b->quiet = 'a', b->quiet_typing = true;
    }
    size_t at = bufs.size();  // after its network's other tabs; *guide and *about, without one, under the first tab
    for (size_t i = 0; i < bufs.size(); i++) if (bufs[i]->srv == s && (name != "*snotices" || bufs[i].get() == s->status)) at = i + 1;  // *snotices: its network's first
    bufs.insert(bufs.begin() + at, std::move(nb));
    ver++;
    if (s && t != BT::STATUS) load_history(b);
    if (cast) cast(web_buf(b, true)), cast(web_lines(b, "lines", 0, 0)), cast(web_order());
    return b;
}
// the name /server gives a network added without one, and so not one of yours: the network's own shows instead
static std::string host_name(const std::string& host) {
    std::string n = host.substr(0, 32);
    std::replace(n.begin(), n.end(), ':', '-');
    return n;
}
std::string Core::net_label(const Server* s) const {
    return s->network.empty() || s->name != host_name(opt("server." + s->name, "host")) ? s->name : s->network;
}
Buffer* Core::find(Server* s, const std::string& name) {
    std::string n = irc_lower(name);
    for (auto& b : bufs) if (b->srv == s && b->type != BT::STATUS && irc_lower(b->name) == n) return b.get();
    return nullptr;
}
Buffer* Core::typed_tab(Server* s) {
    Buffer* b = s->typed_in && time(nullptr) - s->typed_at <= 30 ? by_id(s->typed_in) : nullptr;
    return !b || b->srv != s ? nullptr : b->name == "*channels" ? s->status : b;  // a table: answers don't go in it
}
Buffer* Core::snotices(Server* s) {
    Buffer* b = find(s, "*snotices");
    return b ? b : bufs.size() < MAX_BUFS ? open(s, BT::QUERY, "*snotices") : s->status;
}
Buffer* Core::by_id(int id) {
    for (auto& b : bufs) if (b->id == id) return b.get();
    return nullptr;
}
void Core::close(Buffer* b) {
    if (b == home) return;
    size_t i = 0;
    while (bufs[i].get() != b) i++;
    if (active == b) select(bufs[i - 1].get());  // home is always first
    int id = b->id;
    if (split_buf == b) split_buf = nullptr;
    if (ask_buf == b) ask_buf = nullptr, ask_done = nullptr;
    log_close(b);
    bufs.erase(bufs.begin() + i);
    ver++;
    if (cast) cast("{\"t\":\"close\",\"buf\":" + std::to_string(id) + "}"), cast(web_order());
}
int Core::tab_num(const Buffer* b) const {
    int n = 0;
    for (auto& p : bufs) {
        n += p->srv != nullptr;
        if (p.get() == b) return b->srv ? n : b == home ? 0 : -1;
    }
    return -1;
}
Buffer* Core::by_num(const std::string& s) const {
    if (s.empty() || s.size() > 6 || s.find_first_not_of("0123456789") != std::string::npos) return nullptr;
    int n = atoi(s.c_str());
    if (!n) return home;
    for (auto& p : bufs) if (p->srv && !--n) return p.get();
    return nullptr;
}
void Core::go_console() {
    if (active != home) return select(home);
    if (Buffer* b = by_id(console_from)) select(b);
}
void Core::mark_all_read() {
    for (auto& b : bufs) if (b->activity || b->unread) b->activity = b->unread = 0, mark_read(b.get()), changed(b.get());
    ver++;
}
void Core::select(Buffer* b) {
    if (b == home && active != b) console_from = active->id;
    if (split_buf == b && active != b) split_buf = active;  // the other pane's tab picked: the panes swap
    active = b, b->activity = b->unread = 0;
    changed(b), mark_read(b);
    if (cast) cast(web_buf(b, false)), cast("{\"t\":\"active\",\"buf\":" + std::to_string(b->id) + "}");
}

void Core::print(Buffer* b, LK k, const std::string& text, const std::string& nick, bool self) {
    Line l{line_ts ? line_ts : time(nullptr), k, nick, text, self};
    l.e2e = next_e2e, next_e2e = false;
    if (!next_whisper.empty()) l.edit().whisper.swap(next_whisper);
    l.badge_kind = next_badge, next_badge = 0;
    std::string from;
    from.swap(next_from);
    bool talk = k == LK::MSG || k == LK::ACTION || k == LK::NOTICE, star = star_tab(b), snote = l.badge_kind == 's', still = star || next_hilight < 0;  // still: no bell
    if (snote) l.hilight = snote_parse(l).alert;  // it colors the tab, no more
    else if (talk && !self && b->srv && !b->srv->nick.empty()) {  // our nick, as a word of its own
        std::string t = irc_lower(text), n = irc_lower(b->srv->nick);
        auto part = [&](size_t i) { return i < t.size() && (isalnum((unsigned char)t[i]) || strchr("_-[]{}|^", t[i])); };
        for (size_t at = t.find(n); at != std::string::npos && !l.hilight; at = t.find(n, at + 1))
            l.hilight = !(at && part(at - 1)) && !part(at + n.size());
        if (!l.hilight) l.hilight = hilight_word(b->srv, text);
    }
    if (b->muted) l.hilight = false;
    if (next_hilight) l.hilight = next_hilight > 0, next_hilight = 0;
    if (l.e2e && (k == LK::MSG || k == LK::ACTION) && !hist_into && on("general", "e2e_effect") && now_ms)  // in place of typing_effect for it
        l.fx_at = now_ms(), typing_until = std::max(typing_until, l.fx_at + E2E_FX_MS + 50);
    else if (talk && !self && !snote && b->srv && !hist_into && on("general", "typing_effect") && now_ms)
        l.typed_at = now_ms(), typing_until = std::max(typing_until, l.typed_at + 2100);
    if (!self && !still && !hist_into && !b->muted && (l.hilight || (talk && b->type == BT::QUERY))) bells++;  // bell_notifications
    l.msgid = cur_msgid;
    if (b->quiet && !self && !(on("eventshidemgr", "enabled") && opt("eventshidemgr", "quiet") == "fold") && (k == LK::JOIN || k == LK::PART || k == LK::QUIT || k == LK::NICK || k == LK::MODE || k == LK::HOST)) {
        auto it = b->nicks.find(irc_lower(nick));
        if (b->quiet == 'a' || it == b->nicks.end() || time(nullptr) - it->second.spoke > 300) return;  // ponytail: a quit is printed after the nick left the list, so smart hides those
    }
    if (hist_into) { hist_into->push_back(std::move(l)); return; }  // chathistory: put in place when its batch ends
    bool kicked = self && k == LK::PART;  // or our own /part from another tab
    if (b != active && (!self || kicked)) {
        int a = l.hilight ? 3 : star ? 1 : talk && b->type == BT::QUERY && !b->muted ? 3 : talk ? 2 : 1;
        if (star ? b->name != "*channels" : talk) b->unread++;  // *snotices, *raw: any line is news there; *channels is one table
        std::string want = sopt(b->srv, "activity");  // /set activity; unread counts as before
        if (!kicked && ((want == "messages" && a < 2 && k != LK::NOTICE) || (want == "highlights" && !l.hilight && !(b->type == BT::QUERY && talk && k != LK::NOTICE && !b->muted)))) a = 0;
        if (a > b->activity) b->activity = a;
        b->web_dirty = true;
    }
    l.id = next_line++;
    if ((k == LK::MSG || k == LK::ACTION) && b->srv && b->type != BT::STATUS && on("preview", "enabled")) preview(b, l);
    log_line(b, l);
    b->lines.push_back(std::move(l)), b->added++;
    size_t max = std::clamp(atoi(opt("general", "scrollback").c_str()), 50, 1000);
    while (b->lines.size() > max) b->lines.pop_front();
    ver++;
    if (cast) {
        cast("{\"t\":\"line\",\"buf\":" + std::to_string(b->id) + ",\"u\":" + std::to_string(b->unread) + ",\"line\":" + web_line(b->lines.back()) + "}");
        if (b != home && !still && (b->lines.back().hilight || (b->type == BT::QUERY && talk && !self))) cast("{\"t\":\"bell\"}");
    }
    // hilight_window: a copy in the first tab, so what happened while you were away is in one place
    if (b->lines.back().hilight && !star && b != home && b->srv && son(b->srv, "hilight_window")) {
        const Line& o = b->lines.back();
        time_t keep = line_ts;
        line_ts = o.ts, next_hilight = 1;
        print(home, k, "\x02[" + b->srv->name + "/" + (from.empty() ? b->name : from) + "]\x02 " + o.text, o.nick, false);
        line_ts = keep;
    }
}

// ---- networks ------------------------------------------------------------------
Server* Core::by_name(const std::string& name) {
    for (auto& s : servers) if (irc_lower(s->name) == irc_lower(name)) return s.get();
    return nullptr;
}
std::string Core::login_check(const std::string& u, const std::string& p) const {
    if (!name_ok(u)) return "A user name is letters, digits, ., - and _ (up to 32)";
    if (p.size() < 10 || p.size() > 128) return "The password needs 10 to 128 characters";
    return hash_pw ? "" : "No login here";
}
void Core::set_login(const std::string& u, const std::string& hash) {
    cfg["login"]["user"] = u, cfg["login"]["hash"] = hash, save = true;
    if (login_changed) login_changed();
}
std::string Core::wifi_check(const std::string& n, const std::string& p) {
    if (n.empty() || n.size() > 32) return "A network's name has 1 to 32 bytes";
    if (!p.empty() && (p.size() < 8 || p.size() > 63)) return "A Wi-Fi password has 8 to 63 characters; an open network, none";
    return "";
}
std::string Core::set_wifi(const std::string& n, const std::string& p) {
    if (std::string e = wifi_check(n, p); !e.empty()) return e;
    cfg["wifi"]["ssid"] = n, cfg["wifi"]["password"] = p, save = true;
    if (wifi_apply) wifi_apply();
    return "";
}

Server* Core::add_server(const std::string& name) {
    if (servers.size() >= MAX_SERVERS) { print(active, LK::ERROR, "At most " + std::to_string(MAX_SERVERS) + " networks fit on this board"); return nullptr; }
    auto s = std::make_shared<Server>();
    s->name = name, s->nick = opt("server." + name, "nick");
    if (s->nick.empty()) s->nick = opt("general", "nick");
    s->status = open(s.get(), BT::STATUS, name);
    servers.push_back(s);
    e2e_load(s.get());
    if (start_net) start_net(s);
    return s.get();
}
void Core::drop_server(Server* s) {
    s->dead = true, s->want = false;
    for (size_t i = bufs.size(); i-- > 1;) if (bufs[i]->srv == s) close(bufs[i].get());
    servers.erase(std::find_if(servers.begin(), servers.end(), [&](auto& p) { return p.get() == s; }));  // its task holds the last reference
}

void Core::send(Server* s, std::string l) {
    l.erase(std::remove_if(l.begin(), l.end(), [](char c) { return c == '\r' || c == '\n' || c == '\0'; }), l.end());
    if (s->state < SS::REGISTERING || s->sendq.size() >= MAX_SENDQ) return;
    if (s->label_buf && s->caps.count("labeled-response") && !l.empty() && l[0] != '@' && l.rfind("BATCH ", 0) && l.rfind("QUIT", 0)) {  // what a typed command makes the server say comes back with its label: its tab
        std::string id = "i" + std::to_string(s->label_next++);
        s->labels[id] = s->label_buf;
        if (s->labels.size() > 200) s->labels.erase(s->labels.begin());  // ponytail: an unanswered one goes eventually, not the oldest first
        l = "@label=" + id + " " + l;
    }
    bool own = false;
    for (const char* q : {"MARKREAD ", "CHATHISTORY ", "MONITOR ", "ISON "}) own |= l.find(q) != std::string::npos && l.find(q) < l.find(" :");
    s->wrote += !own;
    size_t max = 510 + (l[0] == '@' ? l.find(' ') + 1 : 0);  // the tags have room of their own
    if (l.size() > max) {
        while (max && ((unsigned char)l[max] & 0xc0) == 0x80) max--;  // not half a character
        l.resize(max);
    }
    s->sendq.push_back(l + "\r\n");
}
std::vector<std::string> Core::take(Server* s) {
    long long now = now_ms();
    s->tokens = std::min(5.0, s->tokens + (now - s->tokens_at) / 2000.0), s->tokens_at = now;
    std::vector<std::string> out;
    while (!s->sendq.empty()) {
        bool pong = s->sendq.front().rfind("PONG", 0) == 0;
        if (s->state == SS::CONNECTED && s->tokens < 1 && !pong) break;
        if (s->state == SS::CONNECTED && !pong) s->tokens -= 1;
        if (s->raw_id) raw_show(s, "\xe2\x86\x92 ", s->sendq.front().substr(0, s->sendq.front().size() - 2));
        if (!s->utf8only) if (auto e = opt("server." + s->name, "encoding"); !e.empty()) s->sendq.front() = to_legacy(s->sendq.front(), e);
        out.push_back(std::move(s->sendq.front())), s->sendq.pop_front();
    }
    return out;
}
void Core::connected(Server* s) {
    std::string sec = "server." + s->name, user = opt("general", "user"), pass = opt(sec, "password");
    s->state = SS::REGISTERING, s->inbuf.clear(), s->sendq.clear(), s->caps.clear(), s->caps_ls.clear(), s->nick_tries = 0;
    s->account.clear(), s->keep.clear(), s->keep_try = s->keep_at = 0, s->keep_up = s->keep_offered = false;
    s->nick = opt(sec, "nick").empty() ? opt("general", "nick") : opt(sec, "nick");
    s->markread_off = false, s->umodes.clear(), s->away = s->auto_away = false, s->lag_ms = 0, s->ping_at = 0, s->rx_at = now_ms(), s->tokens = 5, s->tokens_at = now_ms();
    s->prefix_modes = "ov", s->prefix_chars = "@+", s->chantypes = "#&", s->chanmodes = "b,k,l,imnpst";
    s->join_hold = 0, s->utf8only = false;
    s->cap_wait = 0, s->cap_vals.clear(), s->statusmsg.clear(), s->monitor = s->whox = s->listing = false, s->tagdeny.clear(), s->botflag.clear(), s->hist_max = 0;
    s->multi.clear(), s->splits.clear(), s->labels.clear(), s->batch_labels.clear(), s->echo_wait.clear(), s->who_auto.clear(), s->whois.clear(), s->who.clear(), s->avatars.clear(), s->av_sent.clear(), s->av_ask.clear(), s->av_sync.clear(), s->blocked.clear(), s->blocks = false;  // what the last connection was waiting for
    if (on(sec, "cap")) send(s, "CAP LS 302");
    if (!pass.empty()) send(s, "PASS :" + pass);
    send(s, "NICK " + s->nick);
    send(s, "USER " + (user.empty() ? s->nick : user) + " 0 * :" + opt("general", "realname"));
    changed(s->status);
}
void Core::disconnected(Server* s, const std::string& why) {
    if (s->state == SS::CONNECTED && now_ms() - s->up_at > 60000) s->fails = 0;
    s->state = SS::DISCONNECTED, s->sendq.clear(), s->inbuf.clear(), s->hist.clear(), s->typing_at = 0, s->join_hold = 0;
    for (auto& b : bufs)
        if (b->srv == s) {
            b->typing.clear();
            for (auto it = b->lines.rbegin(); it != b->lines.rend(); ++it)
                if ((it->kind == LK::MSG || it->kind == LK::ACTION || it->kind == LK::NOTICE) && it->ts > 1700000000) { s->hist_since = std::max(s->hist_since, it->ts); break; }
        }
    long wait = std::min(300, 5 << std::min(s->fails++, 6));
    s->retry_at = now_ms() + wait * 1000;
    if (s->dead) return;
    std::string t = "Disconnected: " + why + (s->want ? ". Trying again in " + std::to_string(wait) + " s" : "");
    print(s->status, LK::ERROR, t);
    for (auto& b : bufs) {
        if (b->srv != s) continue;
        if (b->joined) print(b.get(), LK::ERROR, t);
        b->joined = false, b->nicks.clear(), changed(b.get(), true);
    }
}
void Core::feed(Server* s, const char* d, size_t n) {
    s->rx_at = now_ms();
    s->inbuf.append(d, n);
    size_t at = 0, nl;
    while ((nl = s->inbuf.find('\n', at)) != std::string::npos) {
        std::string l = s->inbuf.substr(at, nl - at);
        at = nl + 1;
        while (!l.empty() && l.back() == '\r') l.pop_back();
        if (!s->utf8only) if (auto e = opt("server." + s->name, "encoding"); !e.empty()) l = from_legacy(l, e);
        if (s->raw_id) raw_show(s, "\xe2\x86\x90 ", l);
        Msg m;
        if (!irc_parse(l, m)) continue;
        line_ts = m.tags.count("time") ? parse_server_time(m.tags["time"]) : 0;
        cur_msgid = m.tags.count("msgid") ? m.tags["msgid"] : "";
        if (auto bt = m.tags.find("batch"); bt != m.tags.end())
            if (auto h = s->hist.find(bt->second); h != s->hist.end() && h->second.lines.size() < 500) hist_into = &h->second.lines;
        // our own line back (echo-message): the bouncer client that sent it doesn't get it again
        if ((m.cmd == "PRIVMSG" || m.cmd == "NOTICE") && !m.nick.empty() && irc_lower(m.nick) == irc_lower(s->nick)) {
            std::string k = irc_lower(m.p(0)) + " " + m.p(1);
            auto it = std::find_if(s->echo_wait.begin(), s->echo_wait.end(), [&](auto& e) { return e.first == k; });
            if (it != s->echo_wait.end()) bnc_from = it->second, s->echo_wait.erase(it);
        }
        bnc_from_server(s, l, m);
        int lab = 0, was_in = s->typed_in;  // labeled-response: the reply (or the batch it opens) names the command it answers, and so its tab
        long was_at = (long)s->typed_at;
        if (auto lt = m.tags.find("label"); lt != m.tags.end()) {
            if (auto f = s->labels.find(lt->second); f != s->labels.end()) lab = f->second, s->labels.erase(f);
            if (m.cmd == "BATCH" && lab && m.p(0).size() > 1 && m.p(0)[0] == '+') s->batch_labels[m.p(0).substr(1)] = lab;
        } else if (auto bt = m.tags.find("batch"); bt != m.tags.end())
            if (auto f = s->batch_labels.find(bt->second); f != s->batch_labels.end()) lab = f->second;
        if (m.cmd == "BATCH" && m.p(0).size() > 1 && m.p(0)[0] == '-') s->batch_labels.erase(m.p(0).substr(1));
        if (lab) s->typed_in = lab, s->typed_at = time(nullptr), s->label_tab = lab;
        line(s, m);
        if (lab) s->typed_in = was_in, s->typed_at = was_at, s->label_tab = 0;
        bnc_from = 0;
        line_ts = 0, cur_msgid.clear(), hist_into = nullptr;
    }
    s->inbuf.erase(0, at);
    if (s->inbuf.size() > 16384) s->inbuf.clear();  // no line is that long
}

// znc.in/self-message: a bouncer (ZNC, soju, iSekur's) sends what you say from its other clients
// echo-message: ours come back from the server, as sent (soju, iSekur's bouncer, most networks): shown then, once
// message-tags, batch, chathistory, redaction, read-marker, soju's networks: ircv3.cpp
static const std::set<std::string> WANT_CAPS = {"sasl", "server-time", "multi-prefix", "away-notify", "znc.in/self-message", "echo-message", "message-tags", "batch",
                                                "draft/chathistory", "chathistory", "draft/message-redaction", "draft/read-marker", "soju.im/bouncer-networks", "setname",
                                                "draft/pre-away", "draft/account-registration", "account-notify", "extended-join", "chghost", "userhost-in-names", "invite-notify",
                                                "account-tag", "cap-notify", "standard-replies", "draft/channel-rename", "labeled-response", "draft/event-playback", "event-playback", "draft/multiline",
                                                "extended-monitor", "znc.in/playback", "znc.in/server-time-iso", "znc.in/batch", "no-implicit-names", "draft/no-implicit-names", "draft/metadata-2", "causal.agency/passive"};
static bool cap_wanted(Core& c, Server* s, const std::string& w) {  // some only when a setting says so
    const std::string sec = "server." + s->name;
    if (w == "draft/metadata-2") return s->soju() ? c.on(sec, "bouncer_ignores") : c.son(s, "avatars");  // pictures; on soju, its blocked nicks
    if (w == "causal.agency/passive") return c.on(sec, "bouncer_passive");  // pounce, iSekur's bouncer
    if (w.find("no-implicit-names") != std::string::npos) return c.on(sec, "no_implicit_names");  // the nick list then needs NAMES
    return WANT_CAPS.count(w) > 0;
}
static void cap_end(Core& c, Server* s) {  // soju: a connection for one of its networks says which before registering
    if (s->state == SS::CONNECTED) return;    // a late login (/auth) ends with nothing to end
    if (std::string id = c.opt("server." + s->name, "bouncer_netid"); !id.empty()) c.send(s, "BOUNCER BIND " + id);
    c.send(s, "CAP END");
}

// what we learn of a nick, in every channel of the network we share with it (account-tag, ACCOUNT, CHGHOST, SETNAME, WHOX); fn: true if it changed something
static void each_nick(Core& c, Server* s, const std::string& nick, const std::function<bool(Nick&)>& fn) {
    for (auto& b : c.bufs) {
        if (b->srv != s) continue;
        auto it = b->nicks.find(irc_lower(nick));
        if (it != b->nicks.end() && fn(it->second)) c.nick_changed(b.get(), nick);
    }
}
static std::string host_of(const Msg& m) {  // user@host of the prefix
    size_t bang = m.prefix.find('!');
    return bang == std::string::npos ? "" : m.prefix.substr(bang + 1);
}

void Core::line(Server* s, const Msg& m) {
    const std::string &c = m.cmd, sec = "server." + s->name;
    bool me = irc_lower(m.nick) == irc_lower(s->nick);
    std::string host = m.prefix.find('!') == std::string::npos ? "" : " (" + m.prefix.substr(m.prefix.find('!') + 1) + ")";
    auto because = [&](size_t i) { return m.p(i).empty() ? "" : " (" + m.p(i) + ")"; };
    if (!m.nick.empty() && m.prefix.find('!') != std::string::npos) {  // what every message teaches: its account (account-tag), a bot (the bot tag)
        if (auto at = m.tags.find("account"); at != m.tags.end() && s->caps.count("account-tag"))
            each_nick(*this, s, m.nick, [&](Nick& e) { bool ch = e.account != at->second; e.account = at->second; return ch; });
        if (m.tags.count("bot") && (c == "PRIVMSG" || c == "NOTICE")) each_nick(*this, s, m.nick, [&](Nick& e) { bool ch = !e.bot; e.bot = true; return ch; });
    }
    plug_line(s, m);
    if (avatar_line(s, m)) return;
    if (c.size() == 3 && isdigit((unsigned char)c[0])) { numeric(s, m); return; }
    if (c == "TAGMSG" && ignore_drops(s, m)) return;  // typing and reactions of someone ignored
    if (v3_line(s, m)) return;
    // /ignore -j: their joins, parts, quits and nick changes aren't shown (the nick list still follows)
    bool hidej = (c == "JOIN" || c == "PART" || c == "QUIT" || c == "NICK") && !me && ignore_types(s, m.prefix).find('j') != std::string::npos;
    // in a netsplit / netjoin batch: gathered for its one line per tab (v3_line prints it at the batch's end)
    Server::Split* in_split = nullptr;
    if (auto bt = m.tags.find("batch"); bt != m.tags.end() && (c == "JOIN" || c == "QUIT"))
        if (auto f = s->splits.find(bt->second); f != s->splits.end() && f->second.join == (c == "JOIN")) in_split = &f->second;
    auto gather = [&](Buffer* b) {
        if (hidej) return;
        auto& w = in_split->who[b->name];
        if (w.first.size() < 20) w.first.push_back(m.nick);
        w.second++;
    };
    if (c == "PING") send(s, "PONG :" + m.last());
    else if (c == "PONG") { if (s->ping_at) s->lag_ms = (int)(now_ms() - s->ping_at), s->ping_at = 0; }
    else if (c == "CAP") {
        if (m.p(1) == "LS") {
            for (auto& w : split(m.last(), ' '))
                if (!w.empty()) s->caps_ls.insert(w.substr(0, w.find('='))), s->cap_vals[w.substr(0, w.find('='))] = w.find('=') == std::string::npos ? "" : w.substr(w.find('=') + 1);
            if (m.p(2) == "*" && m.params.size() > 3) return;  // more to come
            if (auto sv = s->cap_vals.find("sts"); sv != s->cap_vals.end() && m.p(1) == "LS") {  // STS: over plain text reconnect with TLS now; over checked TLS remember it for "duration"
                std::map<std::string, std::string> kv;
                for (auto& p : split(sv->second, ',')) kv[p.substr(0, p.find('='))] = p.find('=') == std::string::npos ? "" : p.substr(p.find('=') + 1);
                int port = atoi(kv["port"].c_str());
                std::string h = irc_lower(opt(sec, "host"));
                if (!s->conn_tls && !on(sec, "tls") && port > 0 && port < 65536) {
                    print(s->status, LK::INFO, "STS: " + h + " wants TLS, reconnecting on port " + std::to_string(port));
                    s->sts_port = port, s->gen++;  // the network task drops this connection and opens the next at once
                    return;
                }
                if (s->conn_tls && kv.count("duration") && clock_ok) {
                    long dur = atol(kv["duration"].c_str());
                    auto& store = cfg["store.sts"];
                    if (dur > 0) store[h] = std::to_string(s->sts_port ? s->sts_port : port ? port : atoi(opt(sec, "port").c_str())) + " " + std::to_string((long long)time(nullptr) + dur);
                    else store.erase(h);
                    save = true;
                }
            }
            std::string req;
            for (auto& w : WANT_CAPS)
                if (cap_wanted(*this, s, w) && s->caps_ls.count(w) && (w != "sasl" || !sasl_pick(s).empty())) req += (req.empty() ? "" : " ") + w;
            if (req.empty()) cap_end(*this, s);
            else  // in lines that fit: every server cuts at 510 bytes, and one cut name refuses them all
                for (size_t at = 0; at < req.size(); s->cap_wait++) {
                    size_t e = req.size() - at <= 400 ? req.size() : req.rfind(' ', at + 400);
                    send(s, "CAP REQ :" + req.substr(at, e - at)), at = e + 1;
                }
        } else if (m.p(1) == "ACK" || m.p(1) == "NAK") {
            bool sasl_acked = false;
            if (m.p(1) == "ACK") for (auto& w : split(m.last(), ' ')) {
                if (w.empty()) continue;
                if (w[0] == '-') { s->caps.erase(w.substr(1)); if (w == "-draft/metadata-2") avatar_switch(s); continue; }  // on again before this came
                s->caps.insert(w), sasl_acked |= w == "sasl";
                if (w == "draft/metadata-2" && s->state == SS::CONNECTED) blocks_start(s), avatar_start(s), avatar_switch(s);  // or off again
            }
            if (s->cap_wait && --s->cap_wait) return;  // the answers to the other lines first
            if (s->state == SS::CONNECTED && !sasl_acked) return;  // cap-notify's late ones: nothing to start again
            // pre_away: connecting with nobody attached (back after a drop): away from the start; cleared when someone attaches
            if (s->caps.count("draft/pre-away") && !s->pre_away && !attached() && s->state != SS::CONNECTED && son(s, "pre_away")) send(s, "AWAY *"), s->pre_away = true;
            s->sasl_mech = s->caps.count("sasl") ? sasl_pick(s) : "", s->scram_bare.clear(), s->scram_server_sig.clear();
            if (s->sasl_mech.empty()) cap_end(*this, s);
            else send(s, "AUTHENTICATE " + s->sasl_mech);
        } else if (m.p(1) == "NEW") {  // cap-notify: something came after we connected (SASL when services return): ask for what we want
            std::string req;
            for (auto& w : split(m.last(), ' ')) {
                std::string k = w.substr(0, w.find('='));
                if (k.empty() || s->caps.count(k)) continue;
                s->caps_ls.insert(k), s->cap_vals[k] = w.find('=') == std::string::npos ? "" : w.substr(w.find('=') + 1);
                if (cap_wanted(*this, s, k) && (k != "sasl" || !sasl_pick(s).empty())) req += (req.empty() ? "" : " ") + k;
            }
            if (!req.empty()) send(s, "CAP REQ :" + req);
        } else if (m.p(1) == "DEL")
            for (auto& w : split(m.last(), ' ')) {
                s->caps.erase(w), s->caps_ls.erase(w);
                if (w == "draft/metadata-2") avatars_drop(s), s->blocked.clear(), s->blocks = false;
            }
    } else if (c == "AUTHENTICATE") sasl_step(s, m.p(0));
    else if (c == "PRIVMSG" || c == "NOTICE") message(s, m);
    else if (c == "JOIN") {
        Buffer* b = find(s, m.p(0));
        if (me) {
            bool asked = s->join_focus.erase(irc_lower(m.p(0)));
            if (!b) select(b = open(s, BT::CHANNEL, m.p(0)));
            else if (asked) select(b);  // a tab kept after /part, joined again by hand
            b->joined = b->want = true, b->nicks.clear(), b->names_got = false, b->joined_at = time(nullptr);
            if (s->names_off()) b->nicks[irc_lower(m.nick)] = Nick(m.nick, "");  // no NAMES comes: us, and who joins from now on, until the tab is opened or /names asks
            if (son(s, "autojoin_sync")) autojoin_edit(s, b->name, b->key, true);
            print(b, LK::JOIN, "You have joined " + b->name, m.nick, true);
            b->join_id = b->lines.back().id;
            s->av_sync.erase(irc_lower(b->name));
            send(s, "MODE " + b->name);
            hist_fetch(s, b);
        } else if (b) {
            avatar_forget(s, m.nick);  // a nick that was someone else's; its own comes after this
            std::string acct = s->caps.count("extended-join") && m.p(1) != "*" && !m.p(1).empty() ? " [" + m.p(1) + "]" : "";  // JOIN #chan account :real name
            if (in_split) gather(b);
            else if (!hidej) print(b, LK::JOIN, m.nick + host + acct + " has joined " + b->name, m.nick);
            if (s->caps.count("account-notify") && !s->caps.count("extended-join") && s->whox && b->nicks.size() <= 500)  // ask for their account (778 below)
                send(s, "WHO " + m.nick + " %tuhnfar,778"), s->who_auto.insert(irc_lower(m.nick));
        }
        if (b) {
            Nick& e = b->nicks[irc_lower(m.nick)] = {m.nick, ""};
            e.host = host_of(m);
            if (s->caps.count("extended-join") && !me) e.account = m.p(1) == "*" ? "" : m.p(1), e.realname = m.p(2);
            if (me) changed(b, true);
            else nick_changed(b, m.nick);
        }
    } else if (c == "PART" || c == "KICK") {
        Buffer* b = find(s, m.p(0));
        if (!b) return;
        bool kick = c == "KICK";
        std::string who = kick ? m.p(1) : m.nick;
        bool mine = irc_lower(who) == irc_lower(s->nick);
        if (!hidej || kick) print(b, LK::PART, kick ? who + " was kicked by " + m.nick + because(2) : mine ? "You have left " + b->name : who + host + " has left " + b->name + because(1), who, mine);
        b->nicks.erase(irc_lower(who)), nick_changed(b, who);
        if (b->typing.erase(irc_lower(who))) changed(b);
        if (mine) b->joined = b->want = false, b->nicks.clear(), changed(b, true);
        if (!mine) avatar_forget(s, who);
        else for (auto it = s->avatars.begin(); it != s->avatars.end();) avatar_forget(s, (it++)->first);
        if (kick && mine && son(s, "rejoin_on_kick")) {  // a ban makes it fail once (474): no loop
            std::string key = b->key;
            for (auto& x : split(opt(sec, "autojoin"), ',')) { std::string r = trim(x), ch = word(r); if (irc_lower(ch) == irc_lower(b->name) && !trim(r).empty()) key = trim(r); }
            print(b, LK::INFO, "Rejoining " + b->name + " (rejoin_on_kick)");
            send(s, "JOIN " + b->name + (key.empty() ? "" : " " + key));
        }
    } else if (c == "QUIT" || c == "NICK") {
        std::string to = m.p(0);
        bool nick = c == "NICK";
        if (nick && me && !s->keep.empty()) {  // ours again; or another one, typed or given by services: no fight over it
            bool got = irc_lower(to) == irc_lower(s->keep);
            keep_stop(s);
            // IDENTIFY without an account name was for the nick we had: say it again as the right one
            if (auto p = opt(sec, "nickserv_pass"); got && !p.empty() && on(sec, "auto_identify") && s->account.empty()) send(s, "PRIVMSG NickServ :IDENTIFY " + p);
        } else if (!me && irc_lower(m.nick) == irc_lower(s->keep)) keep_grab(s);  // its holder left, or renamed
        if (auto a = s->avatars.extract(irc_lower(m.nick)); nick && a) s->avatars.erase(irc_lower(to)), a.key() = irc_lower(to), s->avatars.insert(std::move(a));
        else if (nick) s->avatars.erase(irc_lower(to));  // whoever had that nick took theirs along
        if (nick && me) s->nick = to, print(s->status, LK::NICK, "You are now known as " + to, to, true);
        for (auto& bp : bufs) {
            Buffer* b = bp.get();
            if (b->srv != s) continue;
            auto it = b->nicks.find(irc_lower(m.nick));
            bool pm = b->type == BT::QUERY && irc_lower(b->name) == irc_lower(m.nick);
            if ((it != b->nicks.end() || pm) && in_split) gather(b);
            else if ((it != b->nicks.end() || pm) && !hidej) print(b, nick ? LK::NICK : LK::QUIT, m.nick + (nick ? " is now known as " + to : host + " has quit" + because(0)), m.nick, me);
            if (it != b->nicks.end()) {
                Nick e = it->second;
                b->nicks.erase(it), e.nick = to, nick_changed(b, m.nick);
                if (nick) b->nicks[irc_lower(to)] = e, nick_changed(b, to);
            }
            if (b->typing.erase(irc_lower(m.nick)) || me || pm) changed(b);
            if (nick && pm && !find(s, to)) b->name = to;
        }
    } else if (c == "MODE") {
        Buffer* b = find(s, m.p(0));
        if (b) mode(s, b, m);
        else {
            bool add = true;
            for (char ch : m.p(1))
                if (ch == '+' || ch == '-') add = ch == '+';
                else if (add ? s->umodes.find(ch) == std::string::npos : true) {
                    if (add) s->umodes += ch;
                    else s->umodes.erase(std::remove(s->umodes.begin(), s->umodes.end(), ch), s->umodes.end());
                }
            print(s->status, LK::MODE, "Your modes: " + m.p(1), m.nick, true);
        }
    } else if (c == "TOPIC") {
        if (Buffer* b = find(s, m.p(0))) {
            b->topic = m.p(1);
            print(b, LK::TOPIC, m.nick + (b->topic.empty() ? " removed the topic" : " changed the topic to: " + b->topic), m.nick, me), changed(b);
        }
    } else if (c == "WALLOPS") {  // with the server notices: oper chatter in one place
        next_badge = 's', print(snotices(s), LK::INFO, "\x02!" + (m.nick.empty() ? m.prefix : m.nick) + "!\x02 " + m.last());
    } else if (c == "AWAY") {
        for (auto& b : bufs)
            if (b->srv == s)
                if (auto it = b->nicks.find(irc_lower(m.nick)); it != b->nicks.end()) it->second.away = !m.params.empty(), nick_changed(b.get(), m.nick);
    } else if (c == "INVITE") {
        Buffer* to = on_screen(s);
        if (ignore_types(s, m.prefix).find('i') != std::string::npos) return;
        if (irc_lower(m.p(0)) != irc_lower(s->nick)) {  // invite-notify: someone else's, in the channel's tab
            if (Buffer* cb = find(s, m.last())) print(cb, LK::INFO, m.nick + " invites " + m.p(0) + " to " + m.last(), m.nick);
            return;
        }
        print(to, LK::INFO, m.nick + " invites you to " + m.last() + ": /join " + m.last(), m.nick);
        bells++;
        Buffer* jb = find(s, m.last());
        if (son(s, "invite_join") && !m.last().empty() && s->chantypes.find(m.last()[0]) != std::string::npos && !(jb && jb->joined) && bufs.size() < MAX_BUFS)
            print(to, LK::INFO, "Joining " + m.last() + ", " + m.nick + " invited you (invite_join)"), send(s, "JOIN " + m.last());
    } else if (c == "CHGHOST") {  // chghost: user host
        if (m.p(0).empty() || m.p(1).empty()) return;
        // a line in every channel you share. Someone else's is noise (/quiet hides it, eventshidemgr folds it); yours (+x, a vhost) is self: never folded or hidden
        for (auto& bp : bufs)
            if (bp->srv == s && bp->type == BT::CHANNEL && bp->nicks.count(irc_lower(m.nick)))
                print(bp.get(), LK::HOST, (me ? std::string("You") : m.nick) + " changed host to " + m.p(0) + "@" + m.p(1), m.nick, me);
        each_nick(*this, s, m.nick, [&](Nick& e) { e.host = m.p(0) + "@" + m.p(1); return true; });
    } else if (c == "ACCOUNT") {  // account-notify: logged in as p(0), "*" = logged out
        std::string a = m.p(0) == "*" ? "" : m.p(0);
        each_nick(*this, s, m.nick, [&](Nick& e) { bool ch = e.account != a; e.account = a; return ch; });
        if (me && !a.empty()) s->markread_off = false;  // our own login (services): read markers work now
    } else if (c == "SETNAME") {
        if (m.p(0).empty()) return;
        if (!me)
            for (auto& bp : bufs)
                if (bp->srv == s && bp->type == BT::CHANNEL && bp->nicks.count(irc_lower(m.nick))) print(bp.get(), LK::HOST, m.nick + " changed real name to " + m.p(0), m.nick);
        each_nick(*this, s, m.nick, [&](Nick& e) { bool ch = e.realname != m.p(0); e.realname = m.p(0); return ch; });
        if (me) print(on_screen(s), LK::INFO, "Your real name is now: " + m.p(0));
    } else if (c == "RENAME") {  // draft/channel-rename: RENAME #old #new :reason; the tab, its key and autojoin follow
        Buffer* b = find(s, m.p(0));
        if (!b || m.p(1).empty()) return;
        std::string old = b->name, nn = m.p(1);
        if (auto k = s->chan_e2e.find(irc_lower(old)); k != s->chan_e2e.end()) { std::string key = k->second; s->chan_e2e.erase(k), s->chan_e2e[irc_lower(nn)] = key; }
        bool aj = autojoin_edit(s, old, "", false);
        if (aj) autojoin_edit(s, nn, b->key, true);
        if (auto w = s->who_auto.find(irc_lower(old)); w != s->who_auto.end()) s->who_auto.erase(w), s->who_auto.insert(irc_lower(nn));
        b->name = nn;
        print(b, LK::INFO, "Channel " + old + " is now " + nn + (m.p(2).empty() ? "" : " (" + m.p(2) + ")"), m.nick);
        changed(b, true);
    } else if (c == "REGISTER" || c == "VERIFY") {  // draft/account-registration: SUCCESS|VERIFICATION_REQUIRED account :message
        print(on_screen(s), LK::INFO, m.last());
        if (m.p(0) == "SUCCESS" && !s->reg_pass.empty() && opt(sec, "sasl_user").empty()) {  // SASL logs in from now on
            cfg[sec]["sasl_user"] = m.p(1), cfg[sec]["sasl_pass"] = s->reg_pass, save = true;
            print(s->status, LK::INFO, "server." + s->name + ".sasl_user and sasl_pass are set: SASL logs you in from the next connect");
        }
        if (m.p(0) == "SUCCESS") s->reg_pass.clear();
    } else if (c == "FAIL" || c == "WARN" || c == "NOTE") {  // standard replies: CMD CODE [context...] :description
        if (m.p(0) == "REGISTER" && c == "FAIL") s->reg_pass.clear();
        if (m.p(0) == "METADATA" && c == "FAIL") s->av_ask.clear(), s->av_sent.clear();
        if (m.p(0) == "MARKREAD" && m.p(1) == "ACCOUNT_REQUIRED") s->markread_off = true;
        if (m.p(0) == "MARKREAD" || (m.p(0) == "CHATHISTORY" && m.p(1) == "INVALID_TARGET")) return;  // read markers without an account; no history for a nick
        std::string ctx;
        for (size_t i = 2; i + 1 < m.params.size(); i++) ctx += " " + m.params[i];
        print(on_screen(s), c == "NOTE" ? LK::INFO : LK::ERROR, (c == "WARN" ? "Warning: " : "") + (m.p(0) == "*" || m.p(0).empty() ? "" : m.p(0) + ": ") +
              (m.params.size() > 2 ? m.params.back() : m.p(1)) + " (" + m.p(1) + ctx + ")");
    } else if (c == "ERROR") print(s->status, LK::ERROR, m.last());
}

void Core::mode(Server* s, Buffer* b, const Msg& m) {
    auto kinds = split(s->chanmodes + ",,,", ',');
    bool add = true;
    size_t arg = 2;
    std::string all = m.p(1);
    for (size_t i = 2; i < m.params.size(); i++) all += " " + m.p(i);
    for (char ch : m.p(1)) {
        if (ch == '+' || ch == '-') { add = ch == '+'; continue; }
        if (size_t i = s->prefix_modes.find(ch); i != std::string::npos) {
            auto it = b->nicks.find(irc_lower(m.p(arg++)));
            if (it == b->nicks.end() || i >= s->prefix_chars.size()) continue;
            std::string& p = it->second.prefix;
            char pc = s->prefix_chars[i];
            p.erase(std::remove(p.begin(), p.end(), pc), p.end());
            if (add) p += pc;
            std::sort(p.begin(), p.end(), [&](char x, char y) { return s->prefix_chars.find(x) < s->prefix_chars.find(y); });
            nick_changed(b, it->second.nick);
            continue;
        }
        if (kinds[0].find(ch) != std::string::npos) { arg++; continue; }  // a list: bans and such
        if (kinds[1].find(ch) != std::string::npos || (add && kinds[2].find(ch) != std::string::npos)) {
            if (ch == 'k') b->key = add ? m.p(arg) : "";
            arg++;
        }
        b->modes.erase(std::remove(b->modes.begin(), b->modes.end(), ch), b->modes.end());
        if (add) b->modes += ch;
    }
    print(b, LK::MODE, "mode/" + b->name + " [" + all + "] by " + m.nick, m.nick, irc_lower(m.nick) == irc_lower(s->nick)), changed(b);
}

static std::string said_to(const Server* s, std::string to) {  // @#channel (to its operators): the channel
    const std::string& ranks = s->statusmsg.empty() ? s->prefix_chars : s->statusmsg;
    while (to.size() > 1 && ranks.find(to[0]) != std::string::npos && (ranks.find(to[1]) != std::string::npos || s->chantypes.find(to[1]) != std::string::npos)) to.erase(0, 1);
    return to;
}
bool Core::ignore_drops(Server* s, const Msg& m, bool* strip) {  // /ignore: by what it is, a CTCP too (an ignored user gets no replies)
    bool note = m.cmd == "NOTICE", tags = m.cmd == "TAGMSG", inv = m.cmd == "INVITE";
    if ((!note && !tags && !inv && m.cmd != "PRIVMSG") || irc_lower(m.nick) == irc_lower(s->nick)) return false;
    std::string it = ignore_types(s, m.prefix), to = said_to(s, m.p(0));
    if (it.empty()) return false;
    const std::string& text = m.p(1);
    bool ctcp = !tags && !inv && text.size() > 1 && text[0] == 1 && text.rfind("\1ACTION", 0) != 0, chan = !to.empty() && s->chantypes.find(to[0]) != std::string::npos;
    char t = inv ? 'i' : ctcp ? (text.rfind("\1DCC ", 0) == 0 ? 'd' : 't') : note ? 'n' : chan ? 'c' : 'p';
    if (it.find(t) != std::string::npos) return true;
    if (strip) *strip = !ctcp && it.find('k') != std::string::npos;
    return false;
}

void Core::message(Server* s, const Msg& m) {
    bool strip = false;
    if (ignore_drops(s, m, &strip)) return;
    std::string to = said_to(s, m.p(0)), text = strip ? mirc_strip(m.p(1)) : m.p(1);
    std::string only = to == m.p(0) ? "" : "\x02[" + m.p(0) + "]\x02 ";  // the line says so, or it reads as said to everyone
    bool notice = m.cmd == "NOTICE", chan = !to.empty() && s->chantypes.find(to[0]) != std::string::npos;
    bool server = m.prefix.find('!') == std::string::npos && (m.prefix.find('.') != std::string::npos || m.prefix.empty());
    LK k = notice ? LK::NOTICE : LK::MSG;
    bool locked = !notice && e2e_in(s, to, m.nick, chan, text);
    if (locked) bnc_relay(s, ":" + m.prefix + " " + m.cmd + " " + m.p(0) + " :" + text, m.tags.count("time") ? m.tags.at("time") : "");  // the bouncer's clients get it opened
    // our own, said from a bouncer's other client (znc.in/self-message): in the chat it went to, as ours
    bool self = !m.nick.empty() && irc_lower(m.nick) == irc_lower(s->nick);
    if (text.size() > 1 && text[0] == 1) {  // CTCP
        text = text.substr(1, text.find(1, 1) == std::string::npos ? std::string::npos : text.find(1, 1) - 1);
        std::string cmd = text.substr(0, text.find(' ')), arg = text.size() > cmd.size() ? text.substr(cmd.size() + 1) : "";
        if (cmd == "ACTION" && !notice) k = LK::ACTION, text = arg;
        else if (hist_into || (self && irc_lower(to) != irc_lower(s->nick))) return;  // history, or our own to someone else echoed back: /ctcp said it
        else if (self && s->self_ctcp == m.cmd + text && now_ms() - s->self_ctcp_at < 2000) return;  // to ourselves it comes twice (delivered, and echo-message's copy)
        else if (cmd.rfind("ISEKUR-E2E", 0) == 0) { if (!notice && !locked && !self) e2e_ctcp(s, m.nick, cmd, arg); return; }
        else {  // as iSekur: answered (to ourselves too), and shown where the /ctcp was typed, else in the network's tab
            if (self) s->self_ctcp = m.cmd + text, s->self_ctcp_at = now_ms();
            std::string r, note;
            if (!notice) {
                r = cmd == "VERSION" && on("general", "ctcp_version") ? ctcp_version()
                    : cmd == "PING" && on("general", "ctcp_ping") ? arg.substr(0, 64)
                    : cmd == "TIME" && on("general", "ctcp_time") ? fmt_time(time(nullptr), "%a %d %b %Y %H:%M:%S") : "";
                if (!r.empty() && now_ms() - s->ctcp_at < 2000) r.clear(), note = " (ignored: flood)";  // one reply per 2 s: a flood must not get us killed
                else if (r.empty()) note = " (no reply)";
                if (!r.empty()) s->ctcp_at = now_ms(), send(s, "NOTICE " + m.nick + " :\1" + cmd + " " + r + "\1");
            }
            if (notice && cmd == "PING" && !arg.empty() && arg.find_first_not_of("0123456789") == std::string::npos) {
                char rtt[48];
                snprintf(rtt, sizeof rtt, "%.3fs", (now_ms() - atoll(arg.c_str())) / 1000.0);
                arg = rtt;
            }
            Buffer* cb = notice ? by_id(s->ctcp_buf) : nullptr;
            print(cb && cb->srv == s && cb->name != "*channels" ? cb : s->status, LK::INFO, "CTCP " + cmd + (notice ? " reply" : "") + " from " + m.nick + (arg.empty() ? "" : ": " + arg) + note, m.nick);
            return;
        }
    }
    std::string with = chan || self ? to : m.nick;
    // +draft/channel-context: a private message that belongs to a channel (a bot answering a command there) is shown in
    // it, marked, if we and they are in it. History replays and /e2e conversations stay in the query
    Buffer* ctx = nullptr;
    auto cc = m.tags.find("+draft/channel-context");
    if (cc == m.tags.end()) cc = m.tags.find("+channel-context");
    if (cc != m.tags.end() && !cc->second.empty() && s->chantypes.find(cc->second[0]) != std::string::npos && !chan && !server && !hist_into &&
        !m.nick.empty() && (self || irc_lower(to) == irc_lower(s->nick))) {
        Buffer* cb = find(s, cc->second);
        // ponytail: with no_implicit_names, a sender the nick list hasn't got yet stays in the query
        if (cb && cb->joined && (self || cb->nicks.count(irc_lower(m.nick))) && !locked && !s->e2e.count(irc_lower(with)) && m.p(1).rfind("+iSE2 ", 0) != 0)
            ctx = cb, only = "\x02[only " + (self ? with : std::string("you")) + "]\x02 ";
    }
    // a NOTICE from a server while you are +o/+s: the *snotices tab, not the server's. The source says it, not the text ("*** Notice --
    // ..." is only some ircds' wording): no address and a dot, which a nick can't have. Labeled, it answers a command you typed
    // (/quote CLASS): that command's tab. Said to a channel, it is the channel's, as anyone else's notice there
    bool answer = notice && server && !chan && s->label_tab;
    bool snote = notice && server && !chan && !answer && !hist_into && m.prefix.find('@') == std::string::npos && !m.prefix.empty() &&
                 s->state == SS::CONNECTED && s->umodes.find_first_of("os") != std::string::npos;
    Buffer* b = answer ? typed_tab(s) : snote ? snotices(s) : server && !chan ? s->status : find(s, with);
    if (!b && !chan && !notice && !self && !hist_into && plug_hold(s, m.nick, text, k == LK::ACTION)) return;  // pmguard
    if (ctx) b = ctx;
    if (!b && !chan && !notice && bufs.size() < MAX_BUFS && irc_lower(with) != irc_lower(s->nick)) b = open(s, BT::QUERY, with);
    if (!b) b = s->status, text = chan ? to + ": " + text : text;
    if (chan) if (auto it = b->nicks.find(irc_lower(m.nick)); it != b->nicks.end()) it->second.spoke = time(nullptr);
    if (b->typing.erase(irc_lower(m.nick))) changed(b);  // it was said: no longer typing
    for (const char* t : {"+draft/reply", "+reply"})
        if (auto r = m.tags.find(t); r != m.tags.end()) { text = quote_of(b, r->second) + text; break; }
    // our own line to services, back by echo-message (the automatic IDENTIFY, /ghost): the password isn't shown
    if (std::string low = irc_lower(to); self && (low == "nickserv" || low == "chanserv") && text.find(' ') != std::string::npos) text = text.substr(0, text.find(' ')) + " \u2026";
    next_e2e = locked;
    if (answer) next_hilight = -1;  // our nick in it is no mention
    if (snote || (server && notice && b->name == "*snotices")) next_badge = 's';  // or the answer to a command typed there
    if (ctx) next_whisper = with, next_hilight = !self && !notice && !b->muted;  // said to you: a mention
    if (!chan && !ctx) next_from = m.nick.empty() ? s->name : m.nick;  // as a notice may be in any tab
    long long before = b->added;
    print(b, k, only + text, m.nick.empty() ? s->name : m.nick, self);
    if (b->added > before && !self && !star_tab(b)) plug_msg(s, b, m, text, k, chan, b->lines.back().hilight || (b->type == BT::QUERY && k != LK::NOTICE && !b->muted));
}

bool Core::sts_target(Server* s, int& port) {
    std::string sec = "server." + s->name;
    if (on(sec, "tls")) return false;
    if (s->sts_port) return port = s->sts_port, true;
    auto& store = cfg["store.sts"];
    auto it = store.find(irc_lower(opt(sec, "host")));
    if (it == store.end()) return false;
    long p = 0;
    long long until = 0;
    if (sscanf(it->second.c_str(), "%ld %lld", &p, &until) != 2 || until <= time(nullptr) || p < 1 || p > 65535) {
        if (clock_ok) store.erase(it), save = true;  // lapsed
        return false;
    }
    return port = (int)p, true;
}

void Core::autojoin_now(Server* s) {
    std::string sec = "server." + s->name;
    std::set<std::string> done;
    for (auto& x : bufs)
        if (x->srv == s && x->type == BT::CHANNEL && x->want) done.insert(irc_lower(x->name)), send(s, "JOIN " + x->name + (x->key.empty() ? "" : " " + x->key));
    for (auto& x : split(opt(sec, "autojoin"), ',')) {
        std::string r = x, ch = word(r);
        if (!ch.empty() && done.insert(irc_lower(ch)).second) send(s, "JOIN " + ch + (r.empty() ? "" : " " + r));
    }
}

void Core::numeric(Server* s, const Msg& m) {
    int n = atoi(m.cmd.c_str());
    std::string sec = "server." + s->name;
    Buffer* b = find(s, m.p(1));
    std::string rest;
    for (size_t i = 1; i < m.params.size(); i++) rest += (i > 1 ? " " : "") + m.params[i];
    if (ban_reply(s, m)) return;
    if (keep_refused(s, m)) { s->keep_try = 0; return; }  // tick tries again
    auto answer_tab = [&] { Buffer* t = typed_tab(s); return t ? t : on_screen(s); };
    switch (n) {
    case 901: s->account.clear(); break;  // logged out; then printed as usual
    case 1: {
        s->nick = m.p(0), s->state = SS::CONNECTED, s->up_at = now_ms(), s->tokens = 5;
        if (irc_lower(s->keep) == irc_lower(s->nick)) s->keep.clear();
        print(s->status, LK::INFO, m.last());
        blocks_start(s);  // before the joins: once subscribed soju sends their messages too, so its list comes first
        if (auto p = opt(sec, "nickserv_pass"); !p.empty() && on(sec, "auto_identify")) send(s, "PRIVMSG NickServ :IDENTIFY " + p);
        if (auto u = opt(sec, "umodes"); !u.empty()) send(s, "MODE " + s->nick + " " + u);
        for (std::string p = opt(sec, "perform"); !p.empty();) {  // "/msg x login && /mode y"
            size_t e = p.find("&&");
            std::string c = trim(p.substr(0, e));
            p = e == std::string::npos ? "" : p.substr(e + 2);
            for (size_t at = 0; (at = c.find("$nick", at)) != std::string::npos; at += s->nick.size()) c.replace(at, 5, s->nick);  // past what went in: a server can call us "$nick"
            if (!c.empty()) exec(s->status, c[0] == '/' ? c : "/" + c);
        }
        v3_registered(s);
        if (s->caps.count("znc.in/playback")) {  // ZNC holds the backlog back until asked: what came after the newest line we have (the same second again: the merge drops it)
            time_t last = 0;
            for (auto& x : bufs)
                if (x->srv == s)
                    for (auto it = x->lines.rbegin(); it != x->lines.rend(); ++it)
                        if ((it->kind == LK::MSG || it->kind == LK::ACTION || it->kind == LK::NOTICE) && it->ts > 1700000000) { last = std::max(last, it->ts); break; }
            send(s, "PRIVMSG *playback :PLAY * " + std::to_string((long long)last));
        }
        // +x with a login: the channels see the hidden host only once X / Q set it (396), or 10 s on
        {
            bool x = false, add = true;
            for (char ch : opt(sec, "umodes")) if (ch == '+' || ch == '-') add = ch == '+'; else if (ch == 'x') x = add;
            s->join_hold = on(sec, "join_wait") && x && !opt(sec, "perform").empty() ? time(nullptr) + 10 : 0;
        }
        if (!s->join_hold) autojoin_now(s);
        avatar_start(s);  // behind the joins: there is one queue
        changed(s->status);
        return;
    }
    case 5:
        for (size_t i = 1; i + 1 < m.params.size(); i++) {
            size_t eq = m.params[i].find('=');
            std::string k = m.params[i].substr(0, eq), v = eq == std::string::npos ? "" : m.params[i].substr(eq + 1);
            size_t par = v.find(')');
            if (k == "NETWORK") s->network = v;
            else if (k == "MONITOR") s->monitor = true;
            else if (k == "WHOX") s->whox = true;
            else if (k == "STATUSMSG") s->statusmsg = v;
            else if (k == "BOT") s->botflag = v;
            else if (k == "UTF8ONLY") s->utf8only = true;
            else if (k == "CHATHISTORY") s->hist_max = atoi(v.c_str());
            else if (k == "CLIENTTAGDENY") s->tagdeny = v;
            else if (k == "CHANTYPES" && !v.empty()) s->chantypes = v;
            else if (k == "CHANMODES") s->chanmodes = v;
            else if (k == "PREFIX" && v[0] == '(' && par != std::string::npos) s->prefix_modes = v.substr(1, par - 1), s->prefix_chars = v.substr(par + 1);
        }
        for (auto& x : bufs) if (x->srv == s) x->web_dirty = true;
        return;
    case 396:  // the hidden host is on: join now (then printed as usual)
        if (s->join_hold) s->join_hold = 0, autojoin_now(s);
        break;
    case 305: s->away = s->auto_away = s->pre_away = false; break;
    case 730: case 731: notify_seen(s, m.last(), n == 730, false); return;
    case 303: notify_seen(s, m.last(), true, true); return;
    case 306: s->away = true; break;
    case 352:  // me #chan user host server nick flags :hops realname, from our join's WHO: only the away flag, nothing shown
        if (s->who_auto.count(irc_lower(m.p(1)))) {
            if (Buffer* c = find(s, m.p(1)))
                if (auto it = c->nicks.find(irc_lower(m.p(5))); it != c->nicks.end()) {
                    Nick& e = it->second;
                    e.away = !m.p(6).empty() && m.p(6)[0] == 'G', e.host = m.p(2) + "@" + m.p(3), e.bot = !s->botflag.empty() && m.p(6).find(s->botflag[0]) != std::string::npos;
                    if (size_t sp = m.last().find(' '); sp != std::string::npos) e.realname = m.last().substr(sp + 1);  // "hops realname"
                }
            return;
        }
        break;
    case 354:
        if (m.p(1) == "778" && m.params.size() >= 8) {  // a joiner's: me 778 user host nick flags account :realname
            each_nick(*this, s, m.p(4), [&](Nick& e) {
                e.host = m.p(2) + "@" + m.p(3), e.away = !m.p(5).empty() && m.p(5)[0] == 'G', e.account = m.p(6) == "0" ? "" : m.p(6), e.realname = m.last();
                e.bot = !s->botflag.empty() && m.p(5).find(s->botflag[0]) != std::string::npos;
                return true;
            });
            return;
        }
        // WHOX after our join, "me 777 #chan user host nick flags account :realname": accounts, real names, away and bots for the nick list
        if (m.p(1) == "777" && m.params.size() >= 9) {
            if (b = find(s, m.p(2)); b)
                if (auto it = b->nicks.find(irc_lower(m.p(5))); it != b->nicks.end()) {
                    Nick& e = it->second;
                    e.host = m.p(3) + "@" + m.p(4), e.away = !m.p(6).empty() && m.p(6)[0] == 'G', e.account = m.p(7) == "0" ? "" : m.p(7), e.realname = m.last();
                    e.bot = !s->botflag.empty() && m.p(6).find(s->botflag[0]) != std::string::npos;
                }
            return;
        }
        break;
    case 315:
        if (s->who_auto.erase(irc_lower(m.p(1)))) { if (Buffer* c = find(s, m.p(1))) changed(c, true); return; }
        break;
    case 324: {  // shown on join too, as iSekur (and TheLounge) do, next to the creation time
        if (b) { std::string md = m.p(2); md.erase(std::remove(md.begin(), md.end(), '+'), md.end()); b->modes = md, changed(b); }
        std::string args;
        for (size_t i = 2; i < m.params.size(); i++) args += (i > 2 ? " " : "") + m.params[i];
        return print(b && b->joined ? b : on_screen(s), LK::INFO, "Channel " + m.p(1) + " modes: [" + args + "]");
    }
    case 329:
        if (time_t t = (time_t)atoll(m.p(2).c_str()); t > 0) print(b && b->joined ? b : on_screen(s), LK::INFO, "Channel " + m.p(1) + " created " + fmt_time(t, "%Y-%m-%d %H:%M:%S"));
        return;
    case 333: {  // who set the topic and when (a nick, or nick!user@host)
        std::string who = m.p(2).substr(0, m.p(2).find('!'));
        time_t t = (time_t)atoll(m.p(3).c_str());
        if (!who.empty()) print(b && b->joined ? b : answer_tab(), LK::INFO, "Topic set by " + who + (t > 0 ? " on " + fmt_time(t, "%Y-%m-%d %H:%M") : ""));
        return;
    }
    case 221:  // letters only: a stray byte after them would show in the status bar
        s->umodes.clear();
        for (char ch : m.p(1)) if (isalpha((unsigned char)ch)) s->umodes += ch;
        return print(on_screen(s), LK::INFO, "Your user mode is [+" + s->umodes + "]");
    case 366: case 376:
        if (n == 366 && b) {
            if (b->naming) {  // the join's list fills the nick list, nothing is printed (as iSekur: /names prints the table)
                // then, as iSekur, a WHO for who is away (the nick list greys them, /chanstats counts them); not for huge channels
                if (b->nicks.size() <= 500) s->who_auto.insert(irc_lower(b->name)), send(s, s->whox ? "WHO " + b->name + " %tcuhnfar,777" : "WHO " + b->name);
            }
            b->naming = false;
            if (b->joined && s->names_off()) b->names_got = true;
            if (b->names_show) b->names_show = false, names_table(b, b);
            return;
        }
        break;  // 376: "End of /MOTD command.", as iSekur prints it
    case 331: if (b) { print(b, LK::TOPIC, "No topic is set"); return; } break;
    case 332:
        if (!b || !b->joined) print(answer_tab(), LK::TOPIC, "Topic of " + m.p(1) + ": " + m.p(2));  // asked about a channel you're not on
        if (b) {
            b->topic = m.p(2), changed(b);
            if (b->joined) print(b, LK::TOPIC, "Topic: " + b->topic);
        }
        return;
    case 353:
        if ((b = find(s, m.p(2)))) {
            if (!b->naming) b->naming = true, b->nicks.clear();
            for (std::string w = m.last(), x = word(w); !x.empty(); x = word(w)) {
                size_t i = std::min(x.find_first_not_of(s->prefix_chars), x.size());
                std::string nk = x.substr(i), uh;  // userhost-in-names: nick!user@host
                if (size_t bang = nk.find('!'); bang != std::string::npos) uh = nk.substr(bang + 1), nk.erase(bang);
                if (!nk.empty()) b->nicks[irc_lower(nk)] = {nk, x.substr(0, i)}, b->nicks[irc_lower(nk)].host = uh;
            }
            changed(b, true);
            return;
        }
        break;
    case 443:  // autojoin met the server's own JOINs (an always-on session, NickServ AJOIN). Not a typed /join's answer, nor an /invite's (it names the nick: 4 parameters)
        if (m.params.size() == 3 && !s->label_tab && b && b->joined && time(nullptr) < b->joined_at + 60) return;
        break;
    case 432: case 433: case 436: case 437:
        if ((n == 433 || n == 437) && s->state == SS::REGISTERING && s->keep.empty() && !s->nick_tries) s->keep = s->nick;
        if (s->state == SS::REGISTERING && s->nick_tries < 8) {
            std::string alt = opt("general", "altnick");
            s->nick = !s->nick_tries++ && !alt.empty() ? alt : s->nick.substr(0, 20) + "_";
            send(s, "NICK " + s->nick);
            return;
        }
        break;
    case 902: case 904: case 905: case 906: case 908:
        if (n != 908 && s->state != SS::CONNECTED && son(s, "sasl_fail_disconnect")) {  // 908 only lists the mechanisms
            print(s->status, LK::ERROR, "SASL: " + m.last());
            print(s->status, LK::INFO, "SASL failed: disconnected (sasl_fail_disconnect). /connect tries again");
            send(s, "QUIT"), s->want = false, s->gen++;
            return;
        }
        if (n != 908) cap_end(*this, s);
        break;
    case 903: cap_end(*this, s); break;
    case 900:  // nick!user@host account :You are now logged in as account
        s->markread_off = false, s->account = m.p(2);
        keep_offer(s);
        each_nick(*this, s, s->nick, [&](Nick& e) { bool ch = e.account != m.p(2); e.account = m.p(2); return ch; });
        return print(s->status, LK::INFO, m.p(3));
    case 734: return print(s->status, LK::ERROR, "/notify: " + m.last() + " (" + m.p(1) + " at most)");  // MONITOR's list is full
    }
    // what's left is text: an error or a whois goes where you're looking, the rest to the network's tab
    if (n == 321) { s->list.clear(), s->list_seen = 0, s->listing = true; return; }
    if (n == 322) {
        if (!s->listing) s->list.clear(), s->list_seen = 0, s->listing = true;  // some servers send no 321
        s->list_seen++;
        // ponytail: a big network (50k channels) is cut to the busiest: at LIST_MAX the quieter half goes, topics to 160 bytes
        constexpr size_t LIST_MAX = 3000;
        if (s->list.size() >= LIST_MAX) {
            std::nth_element(s->list.begin(), s->list.begin() + LIST_MAX / 2, s->list.end(), [](auto& a, auto& z) { return a.users > z.users; });
            s->list.resize(LIST_MAX / 2);
        }
        std::string t = m.p(3);
        if (t.size() > 160) { t.resize(160); while (!t.empty() && ((unsigned char)t.back() & 0xc0) == 0x80) t.pop_back(); if (!t.empty() && (unsigned char)t.back() >= 0xc0) t.pop_back(); t += "…"; }
        s->list.push_back({m.p(1), atoi(m.p(2).c_str()), t});
        return;
    }
    if (n == 323) { s->listing = false, list_table(s); return; }
    Buffer* lt = s->label_tab ? by_id(s->label_tab) : nullptr;  // labeled-response: the tab it was typed in, not the one on screen
    if (whois_reply(s, m, lt && lt->srv == s && lt->name != "*channels" ? lt : on_screen(s))) return;  // the tab you asked from, as in iSekur
    if (b && b->type == BT::CHANNEL && m.params.size() > 2) {  // in the channel's own tab its name is implied, as iSekur shows it
        rest.clear();
        for (size_t i = 2; i < m.params.size(); i++) rest += (i > 2 ? " " : "") + m.params[i];
    }
    if ((n == 265 || n == 266) && m.params.size() > 1) rest = m.params.back();  // the text says the numbers again
    bool here = n >= 400 || (n >= 301 && n <= 319) || n == 330 || n == 338 || n == 341 || n == 367 || n == 671 || n == 378 || n == 379;
    Buffer* typed = typed_tab(s);  // as iSekur's: the answer goes where the command was typed
    bool status_only = n == 372 || n == 375 || n == 376 || n == 422 || n == 396 || (s->state != SS::CONNECTED || !s->up_at ? false : n < 300 && now_ms() - s->up_at < 15000);  // the MOTD and the connect burst stay in the server tab
    if (n == 372 || n == 375 || n == 232 || n == 308 || n == 720 || n == 721) next_badge = 'm';  // MOTD, rules, oper MOTD: monospaced in the webchat and sized to fit a phone, as iSekur's
    print(b ? b : status_only ? s->status : typed ? typed : here && n < 900 ? on_screen(s) : s->status, n >= 400 && n < 600 ? LK::ERROR : n >= 902 && n <= 906 && n != 903 ? LK::ERROR : LK::INFO, rest);
}

// ---- commands ------------------------------------------------------------------
void Core::say(Buffer* b, const std::string& text, LK k) {
    Server* s = b->srv;
    if (!s || b->type == BT::STATUS) { print(b, LK::ERROR, "This isn't a chat: /join #channel or /query nick"); return; }
    if (s->state != SS::CONNECTED) { print(b, LK::ERROR, "Not connected to " + s->name + ": that wasn't sent"); return; }
    if (b->type == BT::CHANNEL && !b->joined) { print(b, LK::ERROR, "You're not on " + b->name + ": /join " + b->name); return; }
    const std::string& to = say_to.empty() ? b->name : say_to;
    for (size_t at = 0; at < text.size();) {
        bool enc = say_to.empty() && e2e_on(b);
        size_t e = std::min(text.size(), at + (enc ? 250 : 400) - std::min<size_t>(to.size(), 64));  // sealed it grows by a third
        if (e < text.size()) {  // a long one goes in parts, cut at a space or at least between characters
            size_t sp = text.rfind(' ', e);
            if (sp != std::string::npos && sp > at + 100) e = sp + 1;
            else while (e > at + 1 && ((unsigned char)text[e] & 0xc0) == 0x80) e--;
        }
        std::string p = text.substr(at, e - at);
        at = e;
        std::string body = k == LK::ACTION ? "\1ACTION " + p + "\1" : p;
        if (enc && k != LK::NOTICE) body = e2e_out(b, body);
        if (body == "+iSE2 ") return print(b, LK::ERROR, "Couldn't encrypt that: not sent");
        send(s, (say_tags.empty() ? "" : "@" + say_tags + " ") + (k == LK::NOTICE ? "NOTICE " : "PRIVMSG ") + to + " :" + body);
        s->typing_at = 0;  // said: the typing is over
        if (s->caps.count("echo-message")) {  // it comes back: shown and passed on then
            s->echo_wait.push_back({irc_lower(to) + " " + body, bnc_from});
            if (s->echo_wait.size() > 50) s->echo_wait.pop_front();
            continue;
        }
        bnc_relay(s, ":" + s->nick + "!isekur@isekur " + (k == LK::NOTICE ? "NOTICE " : "PRIVMSG ") + to + " :" + (k == LK::ACTION ? "\1ACTION " + p + "\1" : p));
        next_e2e = enc && k != LK::NOTICE;
        next_whisper = say_to;
        print(b, k, (say_to.empty() ? "" : "\x02[only " + say_to + "]\x02 ") + say_prefix + p, s->nick, true);
    }
}

void Core::keep_sent(Buffer* b, const std::string& line) {
    if (line.empty() || line.size() > 16000 || b == ask_buf || (!b->sent.empty() && b->sent.back() == line)) return;
    for (auto& l : split(line, '\n')) {  // a paste: any of its lines
        std::string t = irc_lower(trim(l));
        for (const char* p : {"/login", "/passwd", "/wifi", "/e2e", "/backup", "/restore", "/perform ", "/oper "}) if (t.rfind(p, 0) == 0) return;
        for (const char* p : {"pass", "identify", "register", "ghost ", "regain ", "recover ", "release ", ".perform "}) if (t.find(p) != std::string::npos) return;
        if (irc_lower(b->name) == "nickserv" && t.rfind("id ", 0) == 0) return;
    }
    b->sent.push_back(line);
    if (b->sent.size() > 100) b->sent.pop_front();  // ponytail: 100 a tab, 40 tabs at most
}

void Core::user_exec(Buffer* b, const std::string& line) {
    auto wrote = [&] { unsigned long n = 0; for (auto& s : servers) n += s->wrote; return n; };
    unsigned long was = wrote();
    bool closing = line.rfind("/close", 0) == 0 || line.rfind("/wc", 0) == 0;  // closing a tab isn't, though it parts
    bool paste = line.find('\n') != std::string::npos;  // pasteguard sends its link later
    exec(b, line);
    if (paste || (!closing && wrote() != was)) spoke = true;
}
void Core::exec(Buffer* b, const std::string& text) {
    if (b == ask_buf && from_web == ask_web) {  // the line asked for: never sent, shown or kept
        auto done = std::move(ask_done);
        ask_buf = nullptr, ask_done = nullptr, changed(b);
        std::string in = text.substr(0, text.find_first_of("\r\n"));
        if (in.empty()) return print(b, LK::INFO, "Cancelled");
        if (done) done(in);
        return;
    }
    int id = b->id;
    if (text.find('\n') != std::string::npos) {  // pasteguard: several lines of chat
        std::vector<std::string> ls;
        for (auto l : split(text, '\n')) { while (!l.empty() && l.back() == '\r') l.pop_back(); if (!l.empty()) ls.push_back(l); }
        if (plug_paste(b, ls) || multi_paste(b, ls)) return;
    }
    for (auto& l : split(text, '\n')) {
        std::string t = l;
        while (!t.empty() && t.back() == '\r') t.pop_back();
        if (t.empty() || !(b = by_id(id))) continue;
        if (t[0] != '/' || t.rfind("//", 0) == 0) {
            std::string said = t[0] == '/' ? t.substr(1) : t;
            if (b->srv && b->name == "*channels") command(b, "list", "filter " + said);  // typed here: a filter
            else if (b->srv && b->name == "*raw") command(b, "raw", said);           // typed here: sent as it is
            else say(b, said, LK::MSG);
            continue;
        }
        std::string args = t.substr(1), cmd;
        size_t sp = args.find(' ');
        cmd = args.substr(0, sp), args = sp == std::string::npos ? "" : args.substr(sp + 1);
        for (auto& ch : cmd) ch = (char)tolower((unsigned char)ch);
        if (b->srv) b->srv->typed_in = b->id, b->srv->typed_at = time(nullptr);
        Server* ls = b->srv;
        int lb = ls ? ls->label_buf : 0;
        if (ls) ls->label_buf = b->id;
        command(b, cmd, args);
        for (auto& x : servers) if (x.get() == ls) ls->label_buf = lb;  // the command may have dropped the network
    }
}

// a command iSekur passes on: upper case, and the free text at the end after a ':', or the server keeps only its first word
std::string to_server(const std::string& given, const std::string& args) {
    std::string cmd = given;
    for (auto& ch : cmd) ch = (char)toupper((unsigned char)ch);
    static const std::map<std::string, int> TRAIL = {{"AWAY", 0}, {"WALLOPS", 0}, {"GLOBOPS", 0}, {"LOCOPS", 0}, {"OPERWALL", 0}, {"KILL", 1}, {"SQUIT", 1}, {"KICK", 2},
                                                     {"KLINE", -1}, {"GLINE", -1}, {"ZLINE", -1}, {"DLINE", -1}, {"SHUN", -1}, {"ELINE", -1}};  // -1: mask [duration]
    std::vector<std::string> w;
    for (auto& x : split(args, ' ')) if (!x.empty()) w.push_back(x);
    std::string a = args;
    if (auto t = TRAIL.find(cmd); t != TRAIL.end()) {
        auto dur = [](const std::string& x) { return !x.empty() && isdigit((unsigned char)x[0]) && x.find_first_not_of("0123456789smhdwy") == std::string::npos; };
        size_t n = t->second >= 0 ? (size_t)t->second : 1 + ((w.size() > 2 && dur(w[1])) || (w.size() > 1 && dur(w[0])));  // a duration after the mask or before it
        size_t at = 0;
        for (size_t i = 0; i < n && at != std::string::npos; i++) at = a.find_first_not_of(' ', at), at = at == std::string::npos ? at : a.find(' ', at);
        if (at != std::string::npos) at = a.find_first_not_of(' ', at);
        if (at != std::string::npos && a[at] != ':') a.insert(at, ":");
    }
    return cmd + (a.empty() ? "" : " " + a);
}

void Core::command(Buffer* b, const std::string& given, std::string args) {
    const CmdInfo* ci = nullptr;
    for (auto& c : COMMANDS) {
        std::string al = std::string(" ") + c.aliases + " ";
        if (given == c.name || al.find(" " + given + " ") != std::string::npos) ci = &c;
    }
    static const std::set<std::string> OPER = {"kill", "gline", "rehash", "sajoin", "wallops", "chghost"};  // in /help, but the server's
    if (ci && OPER.count(ci->name)) {
        if ((given == "sethost" && trim(args).empty()) || ((given == "chghost" || given == "chgident") && split(trim(args), ' ').size() < 2))
            return print(b, LK::ERROR, "Usage: /" + given + (given == "sethost" ? " host" : given == "chghost" ? " nick host" : " nick ident"));  // an empty host could be taken as one
        ci = nullptr;
    }
    Server* s = b->srv;
    auto err = [&](const std::string& e) { print(b, LK::ERROR, e); };
    if (!ci) {
        if (alias_run(b, given, args)) return;
        if (!s) return err("No /" + given + " here: /help lists the commands; in a network's tab it goes to the server");
        if (s->state != SS::CONNECTED) return err("Not connected to " + s->name);
        return send(s, to_server(given, args));  // /list, /kill, /rehash...: as iSekur, to the server as typed
    }
    std::string cmd = ci->name;
    if (plug_command(b, cmd, args)) return;
    if (cmd == "server") return server_cmd(b, args);  // it runs /servers
    command_run(b, *ci, args);
}
// the built-in ones. Its frame is 4.6 KB of the caller's stack, so what runs other commands (aliases, /server) is done above, before it
__attribute__((noinline)) void Core::command_run(Buffer* b, const CmdInfo& info, std::string args) {
    const CmdInfo* ci = &info;
    const std::string cmd = ci->name;
    Server* s = b->srv;
    auto err = [&](const std::string& e) { print(b, LK::ERROR, e); };
    auto usage = [&] { err("Usage: /" + cmd + " " + ci->usage); };
    auto is = [&](std::initializer_list<const char*> l) { return std::any_of(l.begin(), l.end(), [&](const char* x) { return cmd == x; }); };
    auto chan = [&](const std::string& t) { return s && !t.empty() && s->chantypes.find(t[0]) != std::string::npos; };

    // ---- these need a live network
    if (is({"join", "part", "msg", "notice", "nick", "topic", "names", "kick", "ban", "unban", "op", "deop", "voice", "devoice", "mode", "invite", "whois", "whowas", "away", "back", "raw", "ghost"})) {
        if (!s) return err("Go to a network's tab first");
        if (s->state != SS::CONNECTED) return err("Not connected to " + s->name);
    }
    if (cmd == "join") {
        std::string ch = word(args);
        if (ch.empty()) return usage();
        if (ch.find(',') == std::string::npos && !chan(ch)) ch = "#" + ch;
        Buffer* o = find(s, ch);
        if (o && o->joined) return select(o);
        if (bufs.size() >= MAX_BUFS) return err("Too many tabs: /close some");
        if (o) o->key = args;
        s->join_focus.insert(irc_lower(ch));  // a /join of ours takes focus when it's done; autojoin's don't
        send(s, "JOIN " + ch + (args.empty() ? "" : " " + args));
    } else if (cmd == "part") {
        std::string ch = chan(trim(args)) ? word(args) : b->name;
        if (!chan(ch)) return usage();
        if (son(s, "autojoin_sync")) autojoin_edit(s, ch, "", false);
        std::string msg = args.empty() ? opt("general", "part_message") : args;
        Buffer* cb = find(s, ch);
        if (!cb || !cb->joined) return send(s, "PART " + ch + " :" + msg), cb ? close(cb) : void();
        // as iSekur: like /close, the tab goes too, and the network's tab says so
        send(s, "PART " + ch + " :" + msg), print(s->status, LK::INFO, "You left " + ch), close(cb);
    } else if (cmd == "close") {
        if (b == home) return err("The home tab stays");
        if (b->type == BT::STATUS) return err("/disconnect leaves this network, /server del " + s->name + " removes it");
        if (b->joined) send(s, "PART " + b->name + " :" + opt("general", "part_message")), print(s->status, LK::INFO, "You left " + b->name);
        if (b->type == BT::CHANNEL && son(s, "autojoin_sync")) autojoin_edit(s, b->name, "", false);
        close(b);
    } else if (is({"msg", "notice", "query"})) {
        std::string to = word(args);
        if (to.empty() || (args.empty() && cmd != "query")) return usage();
        if (!s) return err("Go to a network's tab first");
        Buffer* o = find(s, to);
        if (cmd == "query") {
            if (chan(to)) return err("/join " + to);
            if (!o && bufs.size() >= MAX_BUFS) return err("Too many tabs: /close some");
            select(o = open(s, BT::QUERY, to));
            if (!args.empty()) say(o, args, LK::MSG);
        } else if (o && (o->joined || o->type == BT::QUERY)) say(o, args, cmd == "notice" ? LK::NOTICE : LK::MSG);
        else {
            send(s, (cmd == "notice" ? "NOTICE " : "PRIVMSG ") + to + " :" + args);
            std::string low = irc_lower(to);  // a password for services isn't shown back
            // as iSekur: with echo-message the server's copy shows it (in a private chat it opens); without, here
            if (!s->caps.count("echo-message")) print(b, cmd == "notice" ? LK::NOTICE : LK::MSG, "-> " + to + ": " + (low == "nickserv" || low == "chanserv" ? word(args) + " \u2026" : args), s->nick, true);
        }
    } else if (cmd == "me") { if (args.empty()) usage(); else say(b, args, LK::ACTION); }
    else if (cmd == "nick") {
        if (args.empty()) return print(b, LK::INFO, "Your nickname is " + s->nick);
        std::string n = word(args);
        s->keep_try = 0;  // the answer is to this one: shown
        if (irc_lower(n) != irc_lower(s->keep)) keep_stop(s);
        send(s, "NICK " + n);
    }
    else if (cmd == "ghost") {  // NickServ disconnects who has our nick; keep_nick takes it when it's gone
        if (s->keep.empty()) return print(b, LK::INFO, "Nothing to take back: your nick wasn't in use when you connected, or you chose another since");
        std::string pw = s->account.empty() ? opt("server." + s->name, "nickserv_pass") : "";  // IDENTIFY's "[account] password": GHOST takes the password
        send(s, "PRIVMSG NickServ :GHOST " + s->keep + (pw.empty() ? "" : " " + pw.substr(pw.rfind(' ') + 1)));
        if (s->ison_at) s->ison_at = now_ms() - 27000;  // ask again in 3 s
        print(b, LK::INFO, "Asked NickServ to disconnect " + s->keep + (b == s->status ? "" : " (its answer is in the server tab)") +
                               (son(s, "keep_nick") ? "" : ", then /nick " + s->keep + " (keep_nick is off)"));
    }
    else if (cmd == "raw") { if (args.empty()) usage(); else send(s, args); }
    else if (cmd == "whois") { std::string n = word(args); if (n.empty()) n = b->name; send(s, "WHOIS " + n + " " + n); }
    else if (cmd == "whowas") { if (trim(args).empty()) usage(); else send(s, "WHOWAS " + trim(args)); }
    else if (is({"away", "back"})) s->auto_away = false, send(s, cmd == "back" || args.empty() ? "AWAY" : "AWAY :" + args);
    else if (is({"topic", "names", "kick", "ban", "unban", "op", "deop", "voice", "devoice"})) {
        std::string target = b->name;  // /topic #chan [text], /names #chan, /kick #chan nick: that channel, from any tab
        if (is({"topic", "names", "kick"}) && chan(args.substr(0, args.find(' ')))) target = word(args), args = trim(args);
        if (target == b->name && b->type != BT::CHANNEL) return err("Only in a channel's tab");
        if (cmd == "topic") {
            if (args == "-delete") send(s, "TOPIC " + target + " :");  // as irssi and WeeChat: "TOPIC #c :" clears it
            else if (args.empty()) send(s, "TOPIC " + target);  // the server's 332 and 333 (or 331) answer: the topic, who set it and when, as on joining
            else send(s, "TOPIC " + target + " :" + args);
        } else if (cmd == "names") {
            if (target == b->name && s->names_off() && !b->names_got) b->names_got = b->names_show = true, send(s, "NAMES " + target);  // the list isn't here yet
            else if (target == b->name) names_table(b, b);
            else send(s, "NAMES " + target);
        } else {
            std::string n = word(args);
            if (n.empty() && cmd == "ban") return (void)more_cmd(b, "bans", "");  // alone: the channel's ban list
            if (n.empty()) return cmd == "kick" || cmd == "topic" ? usage() : err("Usage: /" + cmd + (is({"ban", "unban"}) ? " nick|mask ..." : " nick ..."));
            if (cmd == "kick") return send(s, "KICK " + target + " " + n + (args.empty() ? "" : " :" + args));
            std::vector<std::string> who{n};
            for (auto& x : split(args, ' ')) if (!x.empty()) who.push_back(x);
            char m = is({"ban", "unban"}) ? 'b' : is({"op", "deop"}) ? 'o' : 'v';
            for (size_t i = 0; i < who.size(); i += 4) {  // as many as the server takes per MODE
                std::string modes, list;
                for (size_t k = i; k < who.size() && k < i + 4; k++) {
                    std::string w = who[k];
                    if (m == 'b' && w.find_first_of("!@*") == std::string::npos) w += "!*@*";
                    modes += m, list += " " + w;
                }
                send(s, "MODE " + b->name + (cmd[0] == 'd' || cmd[0] == 'u' ? " -" : " +") + modes + list);
            }
        }
    } else if (cmd == "mode") {
        if (args.empty() || args[0] == '+' || args[0] == '-') args = (b->type == BT::CHANNEL ? b->name : s->nick) + (args.empty() ? "" : " " + args);
        send(s, "MODE " + args);
    } else if (cmd == "invite") {
        std::string n = word(args), ch = args.empty() ? b->name : word(args);
        if (n.empty() || !chan(ch)) return usage();
        send(s, "INVITE " + n + " " + ch);
    }
    // ---- networks and settings
    else if (is({"connect", "disconnect", "reconnect"})) {
        if (Server* named = by_name(args.substr(0, args.find(' '))); named && !args.empty()) s = named, word(args);  // a network's name; else this one, and what follows is the quit message
        if (!s) return err("Not a server's tab: /" + cmd + " name");
        bool waiting = s->want && s->state == SS::DISCONNECTED;  // down, about to try again
        if (cmd != "connect" || s->state == SS::DISCONNECTED) s->gen++;
        if (cmd != "connect" && s->state >= SS::REGISTERING) send(s, "QUIT :" + (args.empty() ? opt("general", "quit_message") : args));
        s->want = cmd != "disconnect", s->fails = 0, s->retry_at = 0;
        if (cmd == "disconnect") for (auto& x : bufs) if (x->srv == s) x->want = false;
        if (cmd == "disconnect" && waiting) print(s->status, LK::INFO, "Stopped reconnecting to " + s->name + ": /connect tries again");
    } else if (cmd == "quit") {
        for (auto& x : servers) {
            send(x.get(), "QUIT :" + (args.empty() ? opt("general", "quit_message") : args));
            x->want = false, x->gen++;
        }
        print(b, LK::INFO, "Disconnecting from every network. /connect name goes back; /detach closes the terminal");
    } else if (cmd == "autojoin") {
        std::string w = word(args);
        if (w == "snap") {  // every network's (here: this one's) autojoin becomes the channels open now
            if (args == "here" && !s) return err("Go to a network's tab first");
            for (auto& x : servers) {
                if (args == "here" && x.get() != s) continue;
                std::string l;
                for (auto& t : bufs) if (t->srv == x.get() && t->type == BT::CHANNEL && t->joined) l += (l.empty() ? "" : ",") + t->name + (t->key.empty() ? "" : " " + t->key);
                cfg["server." + x->name]["autojoin"] = l, save = true;
                did(x->name + ": " + (l.empty() ? "no autojoin now" : "joins " + l + " at every connect"));
            }
            return;
        }
        if (!s) return err("Go to a network's tab first");
        if (w == "auto") {  // this network's autojoin_sync; on puts the open channels in and takes none out
            std::string v = trim(args);
            if (!v.empty() && v != "on" && v != "off") return usage();
            if (!v.empty()) cfg["server." + s->name]["autojoin_sync"] = v, save = true;
            autojoin_open(s);
            std::string is = std::string("Autojoin auto is ") + (son(s, "autojoin_sync") ? "on" : "off") + " on " + s->name;
            return v.empty() ? print(b, LK::INFO, is + " (/autojoin auto on|off)") : did(is + " (saved)");
        }
        if (w == "add" || w == "del") {
            std::string ch = word(args);
            if (ch.empty()) ch = b->type == BT::CHANNEL ? b->name : "";
            if (!chan(ch)) return usage();
            Buffer* o = find(s, ch);
            if (!autojoin_edit(s, ch, !args.empty() ? args : o ? o->key : "", w == "add")) return err(ch + (w == "add" ? " was already in the autojoin" : " wasn't in the autojoin"));
            return did(ch + (w == "add" ? " is joined at every connect now" : " is out of the autojoin"));
        }
        if (!w.empty()) return usage();
        std::string v = opt("server." + s->name, "autojoin"), l;  // "#a keyA,#b": as iSekur, "#a (key), #b"
        for (auto& x : split(v, ',')) { std::string r = x, c = word(r); if (!c.empty()) l += (l.empty() ? "" : ", ") + c + (r.empty() ? "" : " (key)"); }
        print(b, LK::INFO, l.empty() ? "No autojoin channels on " + s->name : "Autojoin on " + s->name + ": " + l);
    } else if (cmd == "set") set(b, args);
    else if (cmd == "theme") theme_cmd(b, args);
    else if (cmd == "clear") {
        b->lines.clear(), ver++;
        if (cast) cast(web_lines(b, "lines", 0, 0));
    }
    else if (cmd == "markall") mark_all_read(), did("Every tab is marked read");
    else if (cmd == "bug") {  // only says where and what to paste: nothing is sent
        print(b, LK::INFO, "\x02Report a bug:\x02 https://github.com/gcanosa/isekur-esp32/issues/new or ask in #iSekur on irc.sekurnet.org");
        print(b, LK::INFO, "  Copy this into it: iSekur " ISEKUR_VERSION " \u00b7 ESP32-S3 (ESP-IDF)");
    }
    else if (cmd == "screensaver") {
        std::string k = word(args);
        if (!k.empty() && std::string(ci->usage).find(k) == std::string::npos) return usage();
        if (!saver_start(k.empty() ? opt("screensaver", "saver") : k)) err("No terminal or webchat attached to show it on");
    } else if (cmd == "plugin" || cmd == "plugins") plugin_cmd(b, args);
    else if (cmd == "e2e") e2e_cmd(b, args);
    else if (cmd == "backup") backup_cmd(b, args);
    else if (cmd == "restore") restore_cmd(b, args);
    else if (cmd == "update") update_cmd(b, args);
    else if (cmd == "split") split_cmd(b, args);
    else if (cmd == "unsplit") split_cmd(b, "off");
    else if (cmd == "lock") lock_cmd(b, args);
    else if (cmd == "exit" || cmd == "restart") exit_cmd(b, cmd, args);
    else if (cmd == "save" || cmd == "reload" || cmd == "checkconf") conf_cmd(b, cmd);
    else if (cmd == "keys") keys_cmd(b, args);
    else if (cmd == "log") {
        if (args == "on" || args == "off") return set(b, "general.log " + args);
        if (!args.empty()) return usage();
        std::string card = sd_status ? sd_status() : log_dir.empty() ? "" : log_dir;
        print(b, LK::INFO, "Logging is " + std::string(on("general", "log") ? "on" : "off") + ". " + (card.empty() ? "No SD card" + std::string(opt("sd", "pins").empty() ? ": set its pins with /set sd.pins" : "") : card));
    } else if (cmd == "upload") {
        std::string p = trim(args);
        if (p.empty()) return err("Usage: /upload <file on the SD card> (the webchat: /upload opens the file picker, or drop one on the page)");
        if (log_dir.empty()) return err("No SD card: a file to send has to be on it (the webchat takes files from your computer)");
        if (p[0] != '/') p = log_dir.substr(0, log_dir.rfind('/')) + "/" + p;  // ponytail: the card's own paths, from its top
        if (p.find("..") != std::string::npos) return err("No .. in the path");
        FILE* f = fopen(p.c_str(), "rb");
        if (!f) return err("Can't read " + p);
        std::string d;
        char buf[4096];
        for (size_t n; d.size() <= (5 << 20) && (n = fread(buf, 1, sizeof buf, f)) > 0;) d.append(buf, n);
        fclose(f);
        if (std::string e = drop_check(b->id, d.size()); !e.empty()) return err(e);
        drop_take(b->id, p.substr(p.rfind('/') + 1), std::move(d));
    } else if (cmd == "logs") print(b, LK::INFO, log_dir.empty() ? "No SD card, so no logs" : "The logs: the webchat's Logs window, or the card's logs folder on a computer (iSekur's /logs reads it)");
    else if (cmd == "twilight") {
        std::string r = twilight_cmd(args);
        print(b, r[0] == '!' ? LK::ERROR : LK::INFO, r[0] == '!' ? r.substr(1) : r);
    }
    // ---- the board
    else if (cmd == "web" || cmd == "bnc") serve_cmd(b, cmd, args);
    else if (cmd == "login" && (args == "keys" || args.rfind("keys ", 0) == 0)) {  // /login keys [del N | clear]
        word(args);
        std::string w = word(args), n = word(args);
        auto v = ssh_keys();
        if (w == "clear") return cfg["login"].erase("ssh_keys"), save = true, did("No SSH keys now: SSH asks the password again");
        if (w == "del") {
            size_t i = (size_t)atoi(n.c_str());
            if (i < 1 || i > v.size()) return err("Usage: /login keys del N (N from /login keys)");
            v.erase(v.begin() + i - 1);
            std::string o;
            for (auto& e : v) o += (o.empty() ? "" : ",") + e;
            cfg["login"]["ssh_keys"] = o, save = true;
            return did("Key " + n + " removed");
        }
        if (!w.empty()) return err("Usage: /login keys [del N | clear]");
        if (v.empty()) return print(b, LK::INFO, "No SSH keys: from your computer, ssh-copy-id " + opt("login", "user") + "@this-board adds yours (the password once)");
        for (size_t i = 0; i < v.size(); i++) {
            auto f = split(v[i], ' ');
            std::string b64 = f.size() > 1 ? f[1] : "";
            print(b, LK::INFO, std::to_string(i + 1) + ". " + f[0] + " ..." + b64.substr(b64.size() > 12 ? b64.size() - 12 : 0) + (f.size() > 2 ? "  " + v[i].substr(f[0].size() + b64.size() + 2) : ""));
        }
        print(b, LK::INFO, "They log in to SSH without the password. /login keys del N removes one, /login keys clear all");
    }
    else if (cmd == "login") {
        std::string u = word(args), p = word(args);
        if (u.empty() || p.empty()) return usage();
        if (std::string e = login_check(u, p); !e.empty()) return err(e);
        run([h = hash_pw, p] { return h(p); }, [this, u](const std::string& hash) {
            bool had = !cfg["login"]["hash"].empty();
            set_login(u, hash);
            did("Saved: SSH and the webchat take " + u + " and that password now" + (had ? "; every browser has to log in again" : ""));
        });
    } else if (cmd == "wifi") {
        std::string n = word(args), p = word(args);
        if (n.empty()) {
            print(b, LK::INFO, split(board_status ? board_status() : "", '\n')[0]);
            return print(b, LK::INFO, "/wifi scan lists the networks; /wifi \"network\" \"password\" joins one");
        }
        if (n == "scan" && p.empty()) return wifi_list(b, true);
        if (std::string e = set_wifi(n, p); !e.empty()) return err(e);
        print(b, LK::INFO, "Saved: joining " + n + ". /wifi shows how it went");
    } else if (cmd == "status") {
        for (auto& l : split(board_status ? board_status() : "", '\n')) if (!l.empty()) print(b, LK::INFO, l);
        for (auto& x : servers) print(b, LK::INFO, x->name + ": " + (x->state == SS::CONNECTED ? "connected as " + x->nick + ", lag " + std::to_string(x->lag_ms) + " ms" : x->want ? "connecting" : "disconnected"));
    } else if (cmd == "reboot") { if (reboot) reboot(); }
    else if (cmd == "detach") err("That is for the SSH terminal");
    else if (cmd == "help") help_cmd(b, args);
    else if (cmd == "guide") guide_cmd(b, args);
    else more_cmd(b, cmd, args);
}

void Core::server_cmd(Buffer* b, std::string args) {
    auto err = [&](const std::string& e) { print(b, LK::ERROR, e); };
    std::vector<std::string> pos;
    std::string name, nick;
    bool tls = false, verify = true, connect = true, nocap = false;
    for (std::string w = word(args); !w.empty(); w = word(args)) {
        if (w == "-tls" || w == "-ssl") tls = true;
        else if (w == "-noverify") verify = false;
        else if (w == "-noconnect") connect = false;
        else if (w == "-save") {}
        else if (w == "-name") name = word(args);
        else if (w == "-nick") nick = word(args);
        else if (w == "-cap" || w == "-nocap") nocap = w == "-nocap";
        else if (w[0] == '-') return err(w + " isn't in this small iSekur");
        else pos.push_back(w);
    }
    if (pos.empty()) {  // as /servers, then how to add one
        if (!servers.empty()) command(b, "servers", "");
        return print(b, servers.empty() ? LK::ERROR : LK::INFO, "Usage: /server host [port] [-tls] [-noverify] [-name name] [-nick nick] [-nocap]");
    }
    if (pos[0] == "del" || pos[0] == "rename") {
        Server* s = pos.size() > 1 ? by_name(pos[1]) : nullptr;
        if (!s) return err("No such network");
        std::string old = "server." + s->name, to = pos.size() > 2 ? pos[2] : "";
        if (pos[0] == "rename") {
            if (!name_ok(to) || by_name(to)) return err("That name can't be used");
            cfg["server." + to] = cfg[old], s->name = s->status->name = to;
            changed(s->status), did("Renamed " + pos[1] + " to " + to);
        } else {
            int id = b->id;
            drop_server(s);
            if (!(b = by_id(id))) b = active;
            print(b, LK::INFO, "Removed " + pos[1]);
        }
        cfg.erase(old), save = true;
        return;
    }
    std::string host = pos[0];
    if (host.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.-:_") != std::string::npos) return err("That isn't a host name");
    if (name.empty()) name = host_name(host);
    if (!name_ok(name)) return err("A name has letters, digits, . _ and -");
    if (pos.size() > 1 && !number(pos[1], 1, 65535)) return err("The port is 1 to 65535");
    Server* s = by_name(name);
    if (!s && !(s = add_server(name))) return;
    auto& kv = cfg["server." + s->name];
    kv["host"] = host, kv["port"] = pos.size() > 1 ? pos[1] : tls ? "6697" : "6667", kv["tls"] = tls ? "true" : "false", kv["tls_verify"] = verify ? "true" : "false";
    if (!nick.empty()) kv["nick"] = nick;
    if (nocap) kv["cap"] = "off";
    save = true;
    if (connect) s->want = true, s->gen++, s->fails = 0, s->retry_at = 0, select(s->status);
}

bool Core::autojoin_edit(Server* s, const std::string& chan, const std::string& key, bool add) {  // [server.x] autojoin: "#a keyA,#b"; false: nothing changed
    std::string& v = cfg["server." + s->name]["autojoin"];
    std::vector<std::pair<std::string, std::string>> l;  // channel, key
    for (auto& x : split(v, ',')) { std::string r = trim(x), ch = word(r); if (!ch.empty()) l.push_back({ch, trim(r)}); }
    auto it = std::find_if(l.begin(), l.end(), [&](auto& e) { return irc_lower(e.first) == irc_lower(chan); });
    if (add && it == l.end()) l.push_back({chan, key});
    else if (add && !key.empty() && it->second != key) it->second = key;
    else if (!add && it != l.end()) l.erase(it);
    else return false;
    std::string o;
    for (auto& [ch, k] : l) o += (o.empty() ? "" : ",") + ch + (k.empty() ? "" : " " + k);
    v = o, save = true;
    e2e_keep(s);  // a channel's key is kept while it is in autojoin
    return true;
}

// merged, nothing comes out: a list not joined yet stays
void Core::autojoin_open(Server* s) {
    if (!son(s, "autojoin_sync")) return;
    for (auto& t : bufs) if (t->srv == s && t->type == BT::CHANNEL) autojoin_edit(s, t->name, t->key, true);
}

// what is wrong with that value for that setting, "" nothing: /set refuses it, /checkconf lists it
std::string Core::value_err(const std::string& sec, const std::string& k, const std::string& v) const {
    Theme t;
    if (k == "theme" && !load_theme(v.empty() ? "default" : v, t)) return "theme '" + v + "' not found (/theme lists them)";
    const Key* i = key_info(sec, k);
    if (!i) return "not a setting here";
    if (i->choices && std::string(i->choices) != "theme" && !v.empty() && (std::string(" ") + i->choices + " ").find(" " + v + " ") == std::string::npos) return k + " is one of: " + i->choices;
    if (k == "avatar_url" && !v.empty() && v != "off" && !avatar_ok(v)) return "avatar_url is an https:// address (up to 480 characters), or off";
    if (k == "port" && !v.empty() && !number(v, 1, 65535)) return "The port is 1 to 65535";
    if (k == "scrollback" && !v.empty() && !number(v, 50, 1000)) return "scrollback is 50 to 1000 lines";
    static const struct { const char *sec, *key; long lo, hi; } RANGE[] = {{"autoaway", "idle", 0, 1440}, {"autoaway", "grace", 0, 3600}, {"screensaver", "idle", 0, 1440}, {"twilight", "night", 1000, 6500}, {"twilight", "dim", 0, 60}, {"twilight", "day", 1000, 6500}, {"twilight", "ramp", 0, 240}, {"twilight", "fade", 0, 600}, {"preview", "max", 0, 10}, {"general", "web_tree_width", 120, 600}, {"general", "web_font_size", 8, 40}, {"general", "tab_bar_width", 10, 60}, {"general", "nicklist_width", 8, 40}, {"general", "nick_width", 0, 20}, {"general", "paste_confirm", 0, 1000}, {"general", "lock_idle", 0, 1440}};
    for (auto& r : RANGE) if (sec == r.sec && k == r.key && !v.empty() && !number(v, r.lo, r.hi)) return k + " is " + std::to_string(r.lo) + " to " + std::to_string(r.hi);
    if ((k == "cpu_levels" || k == "mem_levels") && !v.empty()) {
        int l[3], n = 0;
        if (sscanf(v.c_str(), "%d %d %d %n", &l[0], &l[1], &l[2], &n) != 3 || v[n] || l[0] < 0 || l[0] > l[1] || l[1] > l[2] || l[2] > 100) return k + " is three rising percents, as 50 75 90";
    }
    if (k == "encoding" && !v.empty() && irc_lower(v) != "utf-8" && irc_lower(v) != "utf8" && !legacy_charset_ok(v)) return "encoding " + v + " isn't one the board converts: iso-8859-1, -2, -9, -15, windows-1250, -1251, -1252, koi8-r";
    double la, lo;
    if (k == "location" && !v.empty() && !parse_place(v, la, lo)) return "location is latitude,longitude, as 52.52,13.40";
    if ((k == "start" || k == "end") && !v.empty() && parse_hhmm(v) < 0) return k + " is an hour, as 21:00";
    if (sec == "general" && k == "log" && v == "on" && log_dir.empty()) return "No SD card: logs go only to one" + std::string(opt("sd", "pins").empty() ? ". Its pins first: /set sd.pins clk,mosi,miso,cs" : "");
    if (sec == "wifi" && k == "ap_password" && !v.empty() && (v.size() < 8 || v.size() > 63)) return "8 to 63 characters, or empty for an open network";
    if (sec == "dropzone" && k == "service" && !v.empty())
        for (auto& x : split(v, ' ')) if (!x.empty() && x != "litterbox" && x != "uguu" && x != "catbox" && x.rfind("https://", 0)) return "service is one or more of: litterbox uguu catbox, or your own https:// address";
    if (k == "port" && (sec == "web" || sec == "ssh" || sec == "bnc")) {
        if (!number(v, 1, 65535)) return "A port is 1 to 65535";
        for (const char* o : {"web", "ssh", "bnc"}) if (sec != o && v == opt(o, "port")) return std::string("That is ") + o + "'s port: each needs its own";
    }
    if (sec == "bnc" && k == "replay" && !number(v, 0, 500)) return "0 to 500 lines";
    if (k == "pins" && !v.empty()) {
        auto p = split(v, ',');
        std::set<long> seen;
        for (auto& x : p) if (number(trim(x), 0, 48)) seen.insert(atol(trim(x).c_str()));
        if ((p.size() != 3 && p.size() != 4) || seen.size() != p.size()) return "pins is clk,mosi,miso,cs for an SPI module or clk,cmd,d0 for the SD bus: GPIO numbers 0 to 48, all different";
    }
    if (k == "timezone" && !v.empty() && tz_rule(v).empty()) return "No timezone " + v + ": a city as Europe/Berlin or Berlin, or a POSIX rule as CET-1CEST,M3.5.0,M10.5.0/3";
    if (k == "log_keep" && !v.empty() && keep_days(v) < 0) return "log_keep is days as 30 (or 30d), weeks 2w, months 6m, years 1y; 0 keeps all";
    if (k == "motd" && v.size() > 1000) return "At most 1000 characters";
    if (k == "ntp_server" && v.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-") != std::string::npos) return "That isn't a host name";
    return "";
}

void Core::set(Buffer* b, std::string args) {
    auto err = [&](const std::string& e) { print(b, LK::ERROR, e); };
    std::string k = word(args);
    bool clear = args == "\"\"";
    std::string v = clear ? "" : args, sec = "general";
    if (size_t dot = k.rfind('.'); dot != std::string::npos) sec = k.substr(0, dot), k = k.substr(dot + 1);
    if (k.empty()) {
        for (auto& i : KEYS)
            if (std::string(i.sec) != "server") print(b, LK::INFO, std::string(i.sec) + "." + i.key + " = " + key_show(i, opt(i.sec, i.key)));
        for (auto& s : servers)
            for (auto& i : KEYS)
                if (std::string(i.sec) == "server")
                    if (auto x = opt("server." + s->name, i.key); !x.empty()) print(b, LK::INFO, "server." + s->name + "." + i.key + " = " + key_show(i, x));
        return;
    }
    if (sec == "wifi" && k == "network") {  // not a setting kept: the picker (Core::wifi_pick)
        if (args.empty()) return print(b, LK::INFO, "wifi.network = " + (cfg["wifi"]["ssid"].empty() ? std::string("(none)") : cfg["wifi"]["ssid"])), print(b, LK::INFO, "  /set wifi.network (scan) looks around; /set wifi.network name joins one");
        return wifi_pick(b, v);
    }
    const Key* i = key_info(sec, k);
    if (!i || (sec.rfind("server.", 0) == 0 && !name_ok(sec.substr(7)))) return err("No setting " + sec + "." + k + " here: /set lists them");
    if (args.empty()) {  // as iSekur: the value or the default it falls back to, what it takes, what it does
        auto c = cfg.find(sec);
        bool set = c != cfg.end() && c->second.count(k) && !c->second.at(k).empty();
        std::string def = i->def;
        if (std::string t = sec == "general" ? theme.lay(k, "") : ""; !set && def.empty() && !t.empty()) def = t + ", the theme's";
        print(b, LK::INFO, sec + "." + k + " = " + (i->secret ? (set ? "********" : "(not set)") : set ? key_show(*i, opt(sec, k)) : def.empty() ? "(not set: default)" : def + "  (default)"));
        if (i->secret) return;
        if (i->choices && std::string(i->choices) != "theme") {
            std::string l;
            for (auto& o : split(i->choices, ' ')) if (!o.empty()) l += (l.empty() ? "" : " | ") + o;
            print(b, LK::INFO, "  takes: " + l);
        }
        if (i->help && *i->help) print(b, LK::INFO, std::string("  ") + i->help);
        return;
    }
    if (std::string e = value_err(sec, k, v); !e.empty()) return err(e);
    if (k == "theme") load_theme(v.empty() ? "default" : v, theme);
    if (clear) cfg[sec].erase(k);
    else cfg[sec][k] = v;
    save = true, ver++;
    for (auto& s : servers) {
        if (sec != "general" && sec != "server." + s->name) continue;
        if (k == "autojoin_sync") autojoin_open(s.get());
        if (k == "avatars") avatar_switch(s.get());
        if (k == "avatar_url") avatar_send(s.get());
        if (k == "keep_nick") s->notify_sent = false, s->ison_at = 0;  // the watch list again, with our nick on it or not
    }
    if (k == "timezone") setenv("TZ", tz_rule(opt(sec, k)).c_str(), 1), tzset();
    if (k == "ntp_server" && ntp_apply) ntp_apply();
    if (k == "pins" && sd_apply) sd_apply();
    if (k == "log" && cast) cast(web_theme());
    if (sec == "eventshidemgr" || sec == "dropzone") for (auto& x : bufs) changed(x.get());
    if (k == "typing_effect") typing_quiet(on("general", "typing_effect"));
    if (k == "log_keep") log_prune();
    if ((sec == "update" && k == "url") || k == "check_updates") update_at = 0, update_ver.clear();
    if (cast && (k.rfind("web_", 0) == 0 || k == "own_nick_color" || k == "complete_suffix" || k == "timestamp_hover" || k == "input_prompt" || k == "tab_numbers" || k == "mobile_gestures" || k == "snotice_format")) cast(web_theme());
    if (cast && (k == "theme" || k == "timestamp" || k == "timezone" || k == "scrollback" || k == "timestamp_align")) {
        cast(web_theme());
        if (k != "theme") for (auto& x : bufs) cast(web_lines(x.get(), "lines", 0, x->lines.size()));
    }
    did(sec + "." + k + " = " + (v.empty() ? "(default)" : key_show(*i, v)));
    if (sec == "web" && web_apply) web_apply();
    if (k == "power_save" && power_apply) power_apply();
    if (k == "power_save" && cast) cast(std::string("{\"t\":\"ps\",\"on\":") + (on("general", "power_save") ? "true}" : "false}"));
    if (sec == "bnc" && bnc_apply) bnc_apply();
}

void Core::tick() {
    long long now = now_ms();
    if (!flash.empty() && now >= flash_until) flash.clear(), ver++;
    for (auto& s : servers) {
        if (s->state < SS::REGISTERING) continue;
        if (now - s->rx_at > 180000) { if (s->rx_at) print(s->status, LK::ERROR, "No answer for 3 minutes"), s->gen++, s->rx_at = now; }
        else if (s->state == SS::CONNECTED && !s->ping_at && now - s->rx_at > 60000) s->ping_at = now, send(s.get(), "PING :lag");
    }
    if (bool a = attached(); a != was_attached) {
        was_attached = a;
        for (auto& x : servers) if (a && x->pre_away && x->state >= SS::REGISTERING) send(x.get(), "AWAY"), x->pre_away = false;  // the AWAY * sent while nobody was here
    }
    for (auto& x : servers)
        if (x->join_hold && time(nullptr) >= x->join_hold) {
            x->join_hold = 0;
            info_note(x->status, "No hidden host 10s after connecting (did the login work?): joining the channels anyway");
            autojoin_now(x.get());
        }
    update_tick();
    lock_tick();
    if (now >= prune_at) prune_at = now + 6 * 3600 * 1000LL, log_prune();
    extras();
    web_flush();
}

// ---- /whois ----------------------------------------------------------------
// one reply into the block's fields (label -> value). What has no field of its own keeps the server's words, under Info
static void whois_add(std::map<std::string, std::string>& w, const Msg& m, bool nonick) {
    const std::string& cmd = m.cmd;
    const bool was = w.count("Last seen");  // a whowas: its 312 has the time in place of the server's description
    auto more = [&](const char* k, const std::string& v, const char* sep) { std::string& o = w[k]; o += (o.empty() || v.empty() ? "" : sep) + v; };
    auto tag = [&](const std::string& t) { if (w["Status"].find("✓ " + t) == std::string::npos) more("Status", "✓ " + t, "  "); };
    std::string txt;  // the words, without the nick
    if (nonick) txt = m.p(1).substr(m.p(1).find(' ') + 1);
    else for (size_t i = 2; i < m.params.size(); i++) txt += (i > 2 ? " " : "") + m.params[i];
    std::string low = txt;
    for (auto& c : low) c = (char)tolower((unsigned char)c);
    auto cut = [&](const char* pre) { size_t n = strlen(pre); return low.rfind(pre, 0) == 0 && txt.size() > n ? txt.substr(n) : ""; };
    if (cmd == "317") {  // nick idle signon :seconds idle, signon time
        long idle = atol(m.p(2).c_str());
        std::string t;
        if (idle >= 86400) t += std::to_string(idle / 86400) + "d ";
        if (idle >= 3600) t += std::to_string(idle / 3600 % 24) + "h ";
        if (idle >= 60) t += std::to_string(idle / 60 % 60) + "m ";
        w["Idle"] = t + std::to_string(idle % 60) + "s";
        if (m.params.size() > 4) w["Signed on"] = fmt_time(atol(m.p(3).c_str()), "%Y-%m-%d %H:%M");
    } else if (was && cmd == "312") {
        w["Server"] = m.p(2);
        if (m.params.size() > 3 && !m.p(3).empty()) w["Last seen"] = m.p(3);
    } else if (was && cmd == "330" && m.params.size() > 3) w["Account"] = m.p(2);
    else if (cmd == "312") w["Server"] = m.p(2) + (m.params.size() > 3 && !m.p(3).empty() ? "  " + m.p(3) : "");
    else if (cmd == "319") {
        for (auto& c : split(m.p(2), ' ')) if (!c.empty()) more("Channels", c, "  ");
    } else if (cmd == "301") w["Away"] = m.p(2).empty() || m.p(2) == "*" ? "yes" : m.p(2);  // draft/pre-away: * = not present, no reason
    else if (cmd == "330" && m.params.size() > 3) tag(m.p(2) == w["nick"] ? "Logged in" : "Logged in as " + m.p(2));
    else if (cmd == "307") tag("Registered");
    else if (cmd == "335") tag("Bot");
    else if (cmd == "313") {  // "is an IRC operator", "is a Network Administrator": the server's own title
        std::string t = cut("is an ");
        if (t.empty()) t = cut("is a ");
        if (t.empty() || t.size() > 40) tag("IRC operator"), more("Info", txt, "\n");
        else t[0] = (char)toupper((unsigned char)t[0]), tag(t);
    } else if ((cmd == "671" || cmd == "275") && (low.find("secur") != std::string::npos || low.find("ssl") != std::string::npos || low.find("tls") != std::string::npos)) {
        tag("Secure");
        size_t a = txt.find('['), z = txt.rfind(']');  // "is using a secure connection [TLSv1.3, ...]"
        if (a != std::string::npos && z != std::string::npos && z > a + 1) w["TLS"] = txt.substr(a + 1, z - a - 1);
    } else if (cmd == "338" && m.params.size() > 3) {  // nick [user@host] ip :actually using host
        w["Real host"].clear();
        for (size_t i = 2; i + 1 < m.params.size(); i++) more("Real host", m.params[i], "  ");
    } else if (std::string h = cut("is connecting from ") + cut("is actually connecting from "); !h.empty()) w["Real host"] = h;
    else if (std::string o = cmd == "379" ? cut("is using modes ") : ""; !o.empty()) w["Modes"] = o;
    else if (!txt.empty()) more("Info", txt, "\n");
}

// The block: "╭─ nick ───" ("╭─ nick ─ whowas ───"), a "│ Label      value" row each (WHOIS_LABEL columns for the label, a row's own label blank when
// it goes on), "╰───". Plain text, so a log or a copy reads well; the screens color it by its shape (badge_kind 'w': whois_rows
// in tui.cpp, whoisEl in web/index.html)
std::string whois_text(const std::map<std::string, std::string>& w) {
    auto get = [&](const char* k) { auto it = w.find(k); return it == w.end() ? std::string() : it->second; };
    std::string o = "╭─ " + get("nick") + (w.count("Last seen") ? " ─ whowas" : "") + " ─────────";
    for (const char* k : {"Name", "Status", "Away", "Address", "Real host", "Account", "Server", "Last seen", "Channels", "Modes", "Idle", "Signed on", "TLS", "Info"}) {
        std::string label = k, v = get(k);
        if (v.empty()) continue;
        for (auto& r : split(v, '\n')) label.resize(WHOIS_LABEL, ' '), o += "\n│ " + label + r, label.clear();
    }
    return o + "\n╰─────────";
}

const char* whois_key(const std::string& block) { return block.find("\n│ Last seen ") != std::string::npos ? "whowas" : "whois"; }

// The themes that copy a client word a whois as it does. "\n" in the format starts a row, a row with an empty $word is left out,
// one with $status or $info comes once for each of them. %K %G ... are irssi's and BitchX's colors, %n back to the text's,
// %| (irssi's too) where a long row goes on. whoisOwn in web/index.html is the same
std::vector<std::string> whois_own(const std::string& format, const std::string& block) {
    static const std::map<std::string, const char*> WORD = {{"Name", "name"}, {"Away", "away"}, {"Address", "address"}, {"Real host", "real"}, {"Server", "server"},
        {"Channels", "channels"}, {"Modes", "modes"}, {"Idle", "idle"}, {"Signed on", "signon"}, {"TLS", "tls"}, {"Account", "account"}, {"Last seen", "seen"}};
    std::map<std::string, std::string> v = {{"nick", ""}, {"about", ""}, {"status", ""}, {"info", ""}};
    for (auto& [k, w] : WORD) v[w] = "";
    std::vector<std::string> status, info;
    std::string label;
    for (auto& r : split(block, '\n')) {
        r = mirc_strip(r);
        if (r.rfind("╭─ ", 0) == 0) { v["nick"] = r.substr(strlen("╭─ "), r.find(' ', strlen("╭─ ")) - strlen("╭─ ")); continue; }
        if (r.rfind("│ ", 0) != 0) continue;
        r = r.substr(strlen("│ "));
        std::string l = r.substr(0, WHOIS_LABEL), x = r.size() > WHOIS_LABEL ? r.substr(WHOIS_LABEL) : "";
        if (l.find_first_not_of(' ') != std::string::npos) label = l.substr(0, l.find_last_not_of(' ') + 1);
        if (label == "Info") info.push_back(x);
        else if (label == "Status") {
            for (size_t i = 0, e; (i = x.find("✓ ", i)) != std::string::npos; i = e) {
                i += strlen("✓ "), e = std::min(x.size(), x.find("  ✓ ", i));
                std::string t = x.substr(i, e - i);
                status.push_back(t == "Secure" ? "using a secure connection" : t.rfind("Logged in", 0) == 0 ? "l" + t.substr(1) : t == "Registered" ? "a registered nick" : t == "Bot" ? "a bot"
                    : (strchr("AEIOU", t[0]) ? "an " : "a ") + t);
            }
        } else if (auto w = WORD.find(label); w != WORD.end()) v[w->second] = x;
    }
    if (size_t e = v["server"].find("  "); e != std::string::npos) v["about"] = v["server"].substr(e + 2), v["server"].resize(e);
    if (!v["tls"].empty()) for (auto& t : status) if (t == "using a secure connection") t += " [" + v["tls"] + "]";
    for (size_t i; (i = v["channels"].find("  ")) != std::string::npos;) v["channels"].erase(i, 1);
    auto paint = [](const std::string& t) {
        static const char* const LET = "krgybmpcwKRGYBMPCW";
        static const char* const NUM[] = {"01", "05", "03", "07", "02", "06", "06", "10", "15", "14", "04", "09", "08", "12", "13", "13", "11", "00"};
        std::string o;
        for (size_t i = 0; i < t.size(); i++) {
            char c = t[i] == '%' && i + 1 < t.size() ? t[i + 1] : 0;
            const char* p = c ? strchr(LET, c) : nullptr;
            if (p) o += std::string("\x03") + NUM[p - LET], i++;
            else if (c == 'n') o += '\x0f', i++;
            else if (c == '_') o += '\x02', i++;
            else if (c == '|') o += '\v', i++;
            else o += t[i];
        }
        return o;
    };
    std::vector<std::string> out;
    for (size_t i = 0, e; i <= format.size(); i = e + 2) {
        e = std::min(format.size(), format.find("\\n", i));
        std::string row = format.substr(i, e - i);
        const char* many = row.find("$status") != std::string::npos ? "status" : row.find("$info") != std::string::npos ? "info" : nullptr;
        for (auto& x : !many ? std::vector<std::string>{""} : *many == 's' ? status : info) {
            if (many) v[many] = x;
            std::string o;
            for (auto& [t, val] : bar_format("{" + row + "}", v)) o += val ? t : paint(t);
            if (!o.empty()) out.push_back(o);
        }
    }
    return out;
}

void Core::whois_show(Server* s, Buffer* b) {
    next_badge = 'w', print(b, LK::INFO, whois_text(s->who));
    s->whois.clear(), s->who.clear();
}
// collected until its 318, then one block in the tab you asked from: what matters most (oper, a secure connection, the account)
// comes last on most servers
bool Core::whois_reply(Server* s, const Msg& m, Buffer* to) {
    const std::string& cmd = m.cmd;
    if (cmd == "311" && m.params.size() > 4) {  // "me nick user host * :real name"; some servers leave out the "*"
        if (!s->whois.empty()) whois_show(s, to);  // the one before never got its 318
        s->whois = irc_lower(m.p(1));
        s->who = {{"nick", m.p(1)}, {"Address", m.p(2) + "@" + m.p(3)}, {"Name", m.params.back()}};
        return true;
    }
    // whowas: the same block, one for each time they were here (a 314 each, the newest first), until its 369
    if (cmd == "314" && m.params.size() > 4) {
        if (!s->whois.empty()) whois_show(s, to);
        s->whois = irc_lower(m.p(1));
        s->who = {{"nick", m.p(1)}, {"Address", m.p(2) + "@" + m.p(3)}, {"Name", m.params.back()}, {"Last seen", "earlier (the server doesn't say when)"}};
        return true;
    }
    // Unreal's 275 has no nick parameter: "me :Nick is connected via SSL (secure link)"
    bool nonick = cmd == "275" && m.params.size() == 2 && m.p(1).find(' ') != std::string::npos && irc_lower(m.p(1).substr(0, m.p(1).find(' '))) == s->whois;
    if (s->whois.empty() || !((m.params.size() > 2 && irc_lower(m.p(1)) == s->whois) || nonick)) return false;
    if (cmd == "318" || cmd == "369") return whois_show(s, to), true;
    if (cmd[0] == '4' || cmd[0] == '5') return false;  // every reply about this nick goes in the block (275, 308, 310, 616...); errors don't
    whois_add(s->who, m, nonick);
    return true;
}

// who is in channel c, as iSekur's names_print: "Users in #c: 3", then [@op  ] [ nick ] cells of one width, by rank then name
void Core::names_table(Buffer* to, Buffer* c) {
    Server* s = c->srv;
    struct N { size_t rank; std::string key, mark, nick; };
    auto len = [](const std::string& t) { return (size_t)std::count_if(t.begin(), t.end(), [](char ch) { return (ch & 0xc0) != 0x80; }); };
    const std::string pad = "\u00a0";
    std::vector<N> v;
    size_t w = 0;
    for (auto& [k, e] : c->nicks) {
        size_t r = e.prefix.empty() || !s ? 99 : std::min(s->prefix_chars.find(e.prefix[0]), (size_t)98);
        v.push_back({r, k, e.prefix.empty() ? pad : e.prefix.substr(0, 1), e.nick});
        w = std::max(w, len(e.nick));
    }
    std::sort(v.begin(), v.end(), [](const N& a, const N& b) { return std::tie(a.rank, a.key) < std::tie(b.rank, b.key); });
    std::string grid;
    for (auto& e : v) {
        grid += (grid.empty() ? "[" : " [") + e.mark + e.nick;
        for (size_t i = len(e.nick); i < w; i++) grid += pad;
        grid += "]";
    }
    print(to, LK::INFO, "Users in " + c->name + ": " + std::to_string(v.size()));
    if (!grid.empty()) next_badge = 'n', print(to, LK::INFO, grid), next_badge = 0;
}

void Core::wifi_list(Buffer* b, bool show) {
    if (!wifi_scan) return print(b, LK::ERROR, "No Wi-Fi here");
    if (show) print(b, LK::INFO, "Looking for networks...");
    long long id = b->id;
    wifi_scan([this, id, show](const std::vector<WifiNet>& l) {
        Buffer* x = by_id(id) ? by_id(id) : home;
        std::map<std::string, WifiNet> best;  // a network on several access points: the strongest
        for (auto& w : l) if (!w.ssid.empty() && (!best.count(w.ssid) || best[w.ssid].rssi < w.rssi)) best[w.ssid] = w;
        wifi_seen.clear();
        for (auto& [k, w] : best) wifi_seen.push_back(w);
        std::sort(wifi_seen.begin(), wifi_seen.end(), [](auto& a, auto& b) { return a.rssi > b.rssi; });
        if (cast) cast(web_settings());  // an open Settings window gets the list
        if (!show) return;
        if (wifi_seen.empty()) return print(x, LK::INFO, "No networks found");
        for (auto& w : wifi_seen) print(x, LK::INFO, std::to_string(w.rssi) + " dBm  " + (w.open ? "open    " : "password") + "  " + w.ssid);
        print(x, LK::INFO, "/wifi \"network\" \"password\" joins one; or Settings, Wi-Fi, network");
    });
}

// /set wifi.network: the Settings window's Wi-Fi picker. "(scan)" looks around; a network asks its password (none if open)
// and warns first: joining another drops the webchat and SSH. "" (Close undoing the pick) and the one it is on do nothing
void Core::wifi_pick(Buffer* b, const std::string& v) {
    std::string now = cfg["wifi"]["ssid"];
    if (v.empty() || v == "\"\"") return;
    if (v == "(scan)") return print(b, LK::INFO, "Looking for networks..."), wifi_list(b, false);
    if (v == now && board_status && board_status().find("not connected") == std::string::npos) return print(b, LK::INFO, "Already on " + v);
    if (std::string e = wifi_check(v, ""); !e.empty()) return print(b, LK::ERROR, e);
    auto it = std::find_if(wifi_seen.begin(), wifi_seen.end(), [&](const WifiNet& w) { return w.ssid == v; });
    bool open = it != wifi_seen.end() && it->open;
    std::vector<std::string> info = {
        "!\u26a0 The board leaves " + (now.empty() ? std::string("the setup network") : now) + " to join " + v + ": the webchat and SSH drop for a few seconds.",
        "Come back at the address " + v + " gives it (the serial console and your router show it).",
        on("wifi", "setup_ap") ? "If it can't join (a wrong password), the setup network iSekur-XXXX opens in 2 minutes to fix it." : "If it can't join, wifi.setup_ap is off: only the serial console can fix it then."};
    if (it == wifi_seen.end()) info.push_back("Not in the last scan: (scan) looks again.");
    auto go = [this, b, v](const std::string& p) {
        if (std::string e = set_wifi(v, p); !e.empty()) return print(b, LK::ERROR, e);
        print(b, LK::INFO, "Joining " + v + "...");
    };
    if (open) return ask(b, "yes to join " + v, [go](const std::string&) { go(""); }, false, "Wi-Fi", info);
    ask(b, "password for " + v, [go](const std::string& p) { go(p); }, true, "Wi-Fi", info);
}

std::vector<std::string> Core::ssh_keys() {
    std::vector<std::string> v;
    for (auto& e : split(cfg["login"]["ssh_keys"], ',')) if (!trim(e).empty()) v.push_back(trim(e));
    return v;
}
bool Core::ssh_key_ok(const std::string& type, const std::string& b64) {
    for (auto& e : ssh_keys()) if (split(e, ' ').size() >= 2 && split(e, ' ')[0] == type && split(e, ' ')[1] == b64) return true;
    return false;
}
std::string Core::ssh_key_add(const std::string& line) {
    std::string l = trim(line), type = word(l), b64 = word(l), note = trim(l);
    if (type.rfind("ssh-", 0) != 0 && type.rfind("ecdsa-", 0) != 0) return "Not an SSH public key";
    if (b64.size() < 32 || b64.size() > 2048 || b64.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/=") != std::string::npos) return "Not an SSH public key";
    if (ssh_key_ok(type, b64)) return "";  // there already
    auto v = ssh_keys();
    if (v.size() >= 16) return "16 keys already: /login keys del N first";
    for (auto& ch : note) if (ch == ',' || (unsigned char)ch < ' ') ch = ' ';
    v.push_back(type + " " + b64 + (note.empty() ? "" : " " + note.substr(0, 64)));
    std::string o;
    for (auto& e : v) o += (o.empty() ? "" : ",") + e;
    cfg["login"]["ssh_keys"] = o, save = true;
    return "";
}

// "it's done" (a setting changed, a theme installed): a line in the first tab and a word on the status bar, not in the chat you typed
// it in. Errors and answers stay there (print)
void Core::did(const std::string& text) {
    int was = home->activity;  // no mark on that tab: you just saw it
    print(home, LK::INFO, text), home->activity = was;
    flash = mirc_strip(text), flash_until = (now_ms ? now_ms() : 0) + 4000;
    if (cast) cast("{\"t\":\"flash\",\"x\":" + json_str(flash) + "}");
}
void Core::info_note(Buffer* b, const std::string& text) { next_badge = 'i', print(b ? b : home, LK::INFO, text), next_badge = 0; }

std::string ctcp_version() {
    return "iSekur " ISEKUR_VERSION " :: ESP32-S3 (ESP-IDF) :: modern, secure, lightweight & powerful IRCv3 client :: https://gcanosa.github.io/isekur-site/";
}
