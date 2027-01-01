// /help: the list by group, /help <command> with details and examples; /guide: the first steps, a page at a time in *guide.
// The text is const, so it stays in flash. test.cpp checks that every command in COMMANDS has its entry here.
#include <algorithm>
#include <cstring>
#include <set>
#include "irc.h"

#define B "\x02"
#define R "\x0f"
#define C_GROUP "\x02\x03" "08"
#define C_DIM "\x03" "14"

struct HelpInfo { const char *name, *group, *details, *examples; };  // examples: one per line

static const std::vector<HelpInfo> HELP = {
    // ---- Chat
    {"msg", "Chat", "Sends text to a nick or a channel without going to its tab. A private chat opens for a nick. @#channel reaches only its operators and +#channel its voiced and up, where the server allows it (STATUSMSG, /notice too); such messages show in #channel marked [@#channel].", "/msg bob see you at 8\n/msg #help is anyone here?"},
    {"query", "Chat", "Opens a private chat tab with that nick, and sends the text if there is some.", "/query alice\n/query alice hi there"},
    {"me", "Chat", "An action: shown as \"* you waves\".", "/me waves"},
    {"notice", "Chat", "A notice: it never opens a chat on the other side, and bots never answer one.", "/notice bob the build is done"},
    {"reply", "Chat", "Answers the last message in this tab, or the last one from that nick: it shows with a quote of what you answer. "
                      "Where the server knows IRCv3 replies, other modern clients show it as an answer too. A private message that belongs "
                      "to a channel (a bot answering your command there, IRCv3 channel-context) is shown in that channel as \"[only you]\"; "
                      "/reply, /react and /redact on it stay private.", "/reply sure\n/reply bob that was me"},
    {"react", "Chat", "Puts an emoji on the last message here (or that nick's), where the server allows reactions; others see \"you reacted\".", "/react 👍\n/react 😂 alice"},
    {"redact", "Chat", "Deletes your last message in this tab, for everyone, where the server allows it (IRCv3 message-redaction). The SD log keeps it.", "/redact\n/redact wrong channel"},
    {"spoiler", "Chat", "Sends text black on black (mIRC color 01,01), the way most clients hide a spoiler. In the webchat a click shows it; in the console "
                        "it stays a dark block until /reveal.", "/spoiler the butler did it"},
    {"reveal", "Chat", "Shows the newest spoiler in this tab (or nick's) in the clear, as a line only you see; it isn't logged.", "/reveal\n/reveal alice"},
    {"sv", "Chat", "Your iSekur version, as a CTCP VERSION answer gives it, for you alone; -yes says it here as an action.", "/sv\n/sv -yes"},
    {"ctcp", "Chat", "Asks a client something: VERSION, PING (the answer says the delay), TIME, or your own.", "/ctcp bob VERSION\n/ctcp bob PING"},
    {"e2e", "Chat", "End-to-end encryption with other iSekur users: both sides use the same password, and the server sees only scrambled text. "
                    "In a channel everyone with the password reads it. off stops it. The key is worked out from the password (a few seconds).",
     "/e2e bob our shared secret\n/e2e #team team password\n/e2e off bob"},
    {"away", "Chat", "Marks you away with a message; alone, it brings you back. autoaway does it for you when nobody is attached (/plugin autoaway).", "/away lunch, back at 2\n/away"},
    {"back", "Chat", "No longer away.", "/back"},
    // ---- Channels
    {"join", "Channels", "Joins a channel (the # is added if missing) and takes you to its tab. A key opens a channel that has one (+k).", "/join #isekur\n/join linux\n/join #private secretkey"},
    {"part", "Channels", "Leaves a channel; its tab stays with what was said (/close closes it).", "/part\n/part #linux bye all"},
    {"close", "Channels", "Closes this tab; a channel is left first.", "/close"},
    {"cycle", "Channels", "Leaves this channel and joins it again (to get ops back from a bot, or see the topic fresh).", "/cycle"},
    {"topic", "Channels", "Alone: shows the topic, who set it and when. With text: sets it (where you may); -delete clears it. A #channel first works on that one from any tab.",
     "/topic\n/topic Release on Friday\n/topic -delete\n/topic #isekur"},
    {"names", "Channels", "Lists who is in this channel, ops first. With a #channel: asks the server for that one.", "/names\n/n #isekur"},
    {"invite", "Channels", "Invites a nick to this channel, or the one given.", "/invite bob\n/invite bob #team"},
    {"list", "Channels", "Asks the network for its channels and shows them in a *channels tab of their own: busiest first, with users and topic. "
                         "A mask asks for fewer; sort name or users orders them (twice: the other way); filter keeps the rows with that text. "
                         "Text typed in *channels filters it; /join takes you to one (if the server refuses, its answer is in the server tab).",
     "/list\n/list *linux*\n/list sort name\n/list filter rust"},
    {"autojoin", "Channels", "The channels joined at every connect, kept in the settings. snap keeps the channels you are in now; add and del change the list. auto on|off says whether this network's list follows your tabs (/set autojoin_sync on does the same for every network).",
     "/autojoin\n/autojoin add #isekur\n/autojoin del #old\n/autojoin snap\n/autojoin auto off"},
    {"chanstats", "Channels", "Users, ops, halfops, voices, modes and topic of this channel.", "/chanstats"},
    {"topicrotate", "Channels", "Changes the topic every so many minutes, through topics split by |; off stops it.", "/topicrotate 30 Welcome! | Rules: be nice | Logs at example.org\n/topicrotate off"},
    // ---- Operators
    {"op", "Operators", "Gives operator status (+o).", "/op bob"},
    {"deop", "Operators", "Takes operator status (-o).", "/deop bob"},
    {"halfop", "Operators", "Gives halfop (+h), where the network has it.", "/halfop bob"},
    {"dehalfop", "Operators", "Takes halfop (-h).", "/dehalfop bob"},
    {"voice", "Operators", "Gives voice (+v): they can talk in a moderated channel.", "/voice bob"},
    {"devoice", "Operators", "Takes voice (-v).", "/devoice bob"},
    {"kick", "Operators", "Puts someone out of the channel; they can come back. In a channel's tab the channel can be left out.", "/kick spammer\n/kick bob calm down\n/kick #chan troll bye"},
    {"ban", "Operators", "Bans a mask (nick!user@host, * for any part): who matches can't join. A bare nick bans nick!*@*; /kickban finds the host. Alone: the ban list (/bans).", "/ban\n/ban troll\n/ban *!*@spam.example"},
    {"unban", "Operators", "Lifts a ban.", "/unban *!*@spam.example"},
    {"kickban", "Operators", "Bans the nick's host (*!*@host, when the nick list knows it) and kicks them.", "/kickban troll\n/kb troll bye"},
    {"tempban", "Operators", "As /kickban, and the ban is lifted after the minutes given (while the board is on).", "/tempban troll 10 cool off"},
    {"bans", "Operators", "The channel's ban list. b is the default; e lists the ban exceptions, I the invite exceptions, q the quiets, on servers that have them.", "/bans\n/bans e"},
    {"mode", "Operators", "Alone: this channel's modes. Else sets modes on a channel or on yourself.", "/mode\n/mode +m\n/mode #team +k secret\n/mode mynick +i"},
    {"massop", "Operators", "Ops everyone in the channel, a few at a time.", "/massop"},
    {"massdeop", "Operators", "Deops everyone but you.", "/massdeop"},
    {"massvoice", "Operators", "Voices everyone in the channel.", "/massvoice"},
    {"massdevoice", "Operators", "Takes voice from everyone.", "/massdevoice"},
    {"masskick", "Operators", "Kicks everyone who isn't an op or halfop. It asks first: -yes does it.", "/masskick -yes flood"},
    {"lockdown", "Operators", "Locks the channel against a flood: +mntsi (moderated, no outside messages, topic by ops, secret, invite only).", "/lockdown"},
    {"unlock", "Operators", "Lifts /lockdown: -mi.", "/unlock"},
    // ---- People
    {"nick", "People", "Changes your nick on this network; server.<name>.nick keeps it for the next connect. If your nick is in use when you connect you get altnick, "
                       "and your nick back by itself once it is free (MONITOR, or ISON every 30 seconds). A /nick to another one stops that until the next connect; "
                       "/set keep_nick off turns it off, /set server.<name>.keep_nick off on one network. /ghost doesn't wait.", "/nick coolname"},
    {"ghost", "People", "When your nick was in use as you connected (your old connection, not timed out yet), asks NickServ to disconnect whoever has it (GHOST), "
                        "and the board takes it back (keep_nick). The nick has to be yours: log in first, or have nickserv_pass set. It is suggested when you are "
                        "logged in, and never done by itself: it could be you, on another device.", "/ghost"},
    {"whois", "People", "Who someone is: their host, channels, server, away and idle time. The whole answer comes as one block: a frame in the console, a card in the webchat; "
                         "themes that copy a client (irssi, weechat, bitchx, mirc...) word it as that client does.", "/whois bob"},
    {"whowas", "People", "For someone who left or changed nick: a block as /whois's, marked whowas, for each time they were here, the newest first, with when they "
                          "were last seen. A count shows only that many. How far back it goes is up to the server.", "/whowas bob\n/whowas bob 1"},
    {"avatar", "People", "Your picture, on servers that have avatars (IRCv3 metadata): an https:// address of a square one, kept for this network "
                         "(avatar_url; /set avatar_url gives every network one). off takes it away, a nick shows theirs, alone it shows yours. The webchat draws the "
                         "pictures; your browser loads each from the site its owner chose, which sees your address. /set avatars off turns all of it off, "
                         "/set server.x.avatars off on one network.", "/avatar https://example.org/me.png\n/avatar off\n/avatar ethernet"},
    {"setname", "People", "Changes your real name without reconnecting, where the server allows it (IRCv3 setname).", "/setname Bob the Builder"},
    {"ignore", "People", "Each network has its own list: the same nick elsewhere is often someone else; -w puts it on the list for every network. A bare nick becomes nick!*@*; "
                         "a nick and a type 0-9 takes their address from the nick lists, as mIRC does: 0 *!user@host, 1 *!*user@host, 2 *!*@host, 3 *!*user@*.host, 4 *!*@*.host, 5-9 the same with the nick. "
                         "Without type letters their messages, notices, CTCPs and invites are dropped; with them only those: p private messages, c channel messages, n notices, t CTCPs, i invites, "
                         "d DCCs, j their joins, parts, quits and nick changes, k strips their colors instead. -x makes the mask an exception that is never ignored (a friend on an ignored host). "
                         "-u ends the ignore by itself after that time (60 is seconds, as in mIRC; 30m, 2h, 1d12h, 1w); -r removes. Ignoring a mask again replaces its types and time. "
                         "On soju, /set server.name.bouncer_ignores on (then reconnect) keeps a plain /ignore nick on the bouncer instead, for all your clients there; masks, types and times stay here. "
                         "The board's own bouncer keeps what you ignore from its clients too (/set bnc.ignore off: they get it).",
     "/ignore\n/ignore spammer\n/ignore -u2h spammer\n/ignore -pn bot\n/ignore -j chatty\n/ignore -k rainbow\n/ignore troll 2\n/ignore -w *!*@*.evil.host\n/ignore -x friend!*@*.evil.host\n/ignore -r spammer"},
    {"unignore", "People", "On this network (-w: the list for every network). Use the mask as /ignore lists it. A nick the bouncer keeps (bouncer_ignores, see /help ignore) is taken off there, for all your clients.", "/unignore spammer!*@*\n/unignore -w *!*@*.evil.host"},
    {"notify", "People", "Tells you when a nick comes online or leaves (MONITOR where the server has it, else a look every minute).", "/notify add bob alice\n/notify del bob\n/notify"},
    {"hilight", "People", "Words that light a line up as your nick does, on this network.", "/hilight add release\n/hilight del release\n/hilight"},
    // ---- Networks
    {"server", "Networks", "Adds a network and connects. -tls uses TLS (port 6697 then), -noverify accepts a self-signed certificate, -name names it, "
                           "-nick is your nick there, -noconnect only adds it. del removes one; rename gives it another name, which the tabs show (a network added without -name shows its own). Its settings are server.<name>.*.",
     "/server irc.libera.chat 6697 -tls -name libera\n/server 192.168.1.10 6667 -name home -noconnect\n/server rename libera lib\n/server del lib"},
    {"servers", "Networks", "Your networks: connected or not, your nick, lag, and how many channels.", "/servers"},
    {"connect", "Networks", "Connects a network (this tab's, or the one named).", "/connect\n/connect libera"},
    {"disconnect", "Networks", "Disconnects a network; it stays in the settings. One that is down and keeps trying stops trying (Stop reconnecting in the menu of a right click on its tab).", "/disconnect libera"},
    {"reconnect", "Networks", "Disconnects and connects again.", "/reconnect"},
    {"quit", "Networks", "Disconnects from every network, with a message.", "/quit back soon"},
    {"autoconnect", "Networks", "Whether this network connects when the board starts.", "/autoconnect off"},
    {"perform", "Networks", "Alone, lists this network's on-connect commands (passwords as ********). They run in order once connected, after the user modes (umodes) and before autojoin; $nick in one is your nick there. "
                            "add / set / del / move change the list and keep it at once. preset asks what a login needs and adds it: undernet (X), quakenet (Q), eggdrop (ident), idlerpg; X and Q also add +x. "
                            "\"\" empties it; the old /perform /msg Bot ident pass && /mode me +x still sets all of it at once.",
     "/perform\n/perform preset undernet\n/perform add /msg MyBot ident s3cret\n/perform add /oper me s3cret\n/perform del 2\n/perform \"\""},
    {"raw", "Networks", "Sends a line to the server as it is (any command it knows).", "/raw PRIVMSG bob :hi\n/quote MOTD"},
    {"rawlog", "Networks", "Opens a tab with every line to and from this network as it goes (passwords hidden), to see what's wrong.", "/rawlog"},
    {"certfp", "Networks", "The board's own certificate fingerprint. /set server.<name>.tls_cert on sends it when connecting; tell NickServ once "
                           "(/msg NickServ CERT ADD <fingerprint>) and server.<name>.sasl_mech external logs you in with it alone.", "/certfp"},
    {"auth", "Networks", "Starts the SASL login of this network while you are connected (server.<name>.sasl_user and sasl_pass, or the certificate). "
                         "Rarely needed: when services were down as you connected, or the login failed.", "/auth"},
    {"register", "Networks", "On servers with IRCv3 account registration, asks for a password (hidden) and registers your nick. Some need an email, "
                             "some send a code to it: /verify finishes then. Once it works, sasl_user and sasl_pass are set, and SASL logs you in from then on. "
                             "Elsewhere: /msg NickServ REGISTER.", "/register\n/register you@example.org"},
    {"verify", "Networks", "Sends the code the server emailed after /register (IRCv3 VERIFY).", "/verify mynick 4f2a9c"},
    {"umode", "People", "Sends MODE yournick modes from any tab; alone it shows your user modes. server.<name>.umodes sets them at every connect.", "/umode +x\n/umode -w+i\n/umode"},
    // ---- IRC operators
    {"oper", "IRC operator", "Logs you in as an IRC operator. Without the password it's asked for, hidden and kept out of the input history. "
                             "While you are +o or +s, notices from the server (whatever their wording) and WALLOPS go to a *snotices tab, the network's first, "
                             "each with its kind (CONNECT, EXIT, KILL, BAN, OPER, LINK, SPAM...) in front, the ones to act on highlighted. "
                             "The answer to a command you typed shows where you typed it, if the server has labeled-response. "
                             "Right click a nick there for Whois, Kill and G-line, or the tab to turn its colors, bold and italics off. The nick menu gets Kill and G-line everywhere.", "/oper admin\n/oper admin s3cret"},
    {"kill", "IRC operator", "The user sees \"Killed (yournick (reason))\" and may reconnect; /gline keeps them out.", "/kill troll flooding #help"},
    {"gline", "IRC operator", "/kline (this server) and /zline (an IP, before it registers) take the same; /shun, /ungline, /unkline, /unzline go as typed. "
                              "Durations: 0 (for good), 3600, 30m, 1d, 1w. Alone it lists them.", "/gline *@1.2.3.4 1d spam bots\n/kline *@bad.isp 0 abuse\n/ungline *@1.2.3.4"},
    {"rehash", "IRC operator", "Reloads the server's configuration. /squit server reason unlinks one; /raw RESTART and /raw DIE (here /restart is the board's).", "/rehash"},
    {"sajoin", "IRC operator", "Forces a user into a channel; /sapart out of one, /sanick renames, /samode sets modes, past the channel's rules.", "/sajoin alice #help\n/sapart troll #help\n/samode #chan +o alice"},
    {"wallops", "IRC operator", "/globops and /locops (opers only, the network or this server) work the same way.", "/wallops services restart in 5 minutes"},
    {"chghost", "IRC operator", "Changes a user's host; /chgident their ident, /sethost your own.", "/chghost alice staff.example.org\n/sethost my.vhost"},
    // ---- Tabs and the console
    {"win", "Tabs", "Goes to tab N, as Alt+1..9 do, and to those past 9. The first network is 1, whatever is above it: the console is 0 (Alt+0, which there goes back "
                    "to the tab you came from), and the tabs under it, as *guide, have no number. /set tab_numbers off hides them all in the tab list.", "/win 3\n/win 12\n/win 0"},
    {"markall", "Tabs", "On every network at once: no tab is lit up or has unread lines anymore. Nothing is deleted. Ctrl+R does the same. "
                        "Where the server or bouncer keeps read markers (IRCv3), your other clients on that account see them read too.", "/markall"},
    {"move", "Tabs", "Moves this tab to place N in the list.", "/move 2"},
    {"clear", "Tabs", "Empties this tab (the SD log keeps it all).", "/clear"},
    {"grep", "Tabs", "Shows the lines with that text in this tab, or in every tab with -all.", "/grep release\n/grep -all bob"},
    {"mute", "Tabs", "Nothing in this tab lights up or counts as news (kept for the next start).", "/mute\n/mute off"},
    {"quiet", "Tabs", "Hides joins, parts, quits and mode changes here: all of them, or smart (only of people who haven't spoken lately).", "/quiet smart\n/quiet all\n/quiet off"},
    {"split", "Tabs", "Shows a second tab next to this one in the SSH console: the next tab, or the one given by number or name. side or stack sets the layout "
                      "(else it goes by the window's width). Alt+O, a click in it, or picking its tab types there.", "/split\n/split 3\n/split #linux stack\n/unsplit"},
    {"keys", "Tabs", "Every key of the SSH console, by group, each with its action in [brackets]; the webchat opens its own list (F1 or Alt+K "
                     "there too). /keys set <action> <key> replaces the action's keys, add keeps them too, default goes back to the built-in "
                     "ones; saved at once, for the console and the webchat. Keys are written C-b (Ctrl), M-Right (Alt), F5; C-b>d is two in a row. "
                     "A key can't be a plain letter or arrow on its own.", "/keys\n/keys set close_tab M-q\n/keys add next_tab F8\n/keys default close_tab"},
    {"tabstats", "Tabs", "A line such as \"iSekur Stats: 12 tabs: 8 channels, 2 servers, 1 query, 1 main; 2 plugins\" for you; -yes says it here. "
                         "special counts iSekur's own tabs (*raw, *channels).", "/tabstats\n/tabstats -yes"},
    {"fold", "Tabs", "Hides this network's channels and chats in the console's tab list (and the webchat's): its tab shows +N, lit as their news. "
                     "Ctrl+N/P skip them; /win still goes to them. Again: they're back. In the console, or a tab under it (*guide), it does the same with those tabs. "
                     "Also a click on the arrow in the network's or the console's row in the webchat, and in the right click menu of both.", "/fold"},
    {"typing", "Tabs", "Other people's messages type themselves out, letter by letter (2 s at most), in the console and the webchat. Alone it toggles. "
                       "Quiet mode comes on with it in every channel, and goes off with it where it brought it.", "/typing\n/typing off"},
    {"statusbar", "Tabs", "Items at the right of the console's status bar: up (the board's uptime), cpu (its load), mem (free internal RAM and PSRAM), "
                          "temp (the chip), lag (this network's, else shown only past a second). Alone: what's on. on or off: all of them; "
                          "a list: just those; items then on or off: those added or taken, the rest kept.", "/statusbar\n/statusbar up mem\n/statusbar temp on\n/statusbar off"},
    {"unsplit", "Tabs", "Back to one tab at a time: the same as /split off.", "/unsplit"},
    {"detach", "Tabs", "Closes this SSH session: iSekur stays connected on the board. Alt+D does it too.", "/detach"},
    {"alias", "Tabs", "Your own commands. $1..$9 are the words given, $1- from the first on, $* all of them, $nick, $channel and $server what they say; "
                      "&& runs several. Alone: the list.", "/alias hi /msg $1 hello there!\n/alias j2 /join #$1 && /msg #$1 hi all\n/alias del hi"},
    // ---- Settings and looks
    {"set", "Settings", "Alone: every setting, by section. A name: its value and what it does. With a value: changes it, kept at once. \"\" empties it; "
                        "quotes keep spaces. server.<name>.* are a network's. What it changed is said in the iSekur tab and, for a moment, on the status bar, not in the chat you typed it in "
                        "(so do /theme, /alias, /ignore, /save...); an error or a value you asked for stays in your tab.",
     "/set\n/set general.nick\n/set general.nick bob\n/set sysinfo.separator \" / \"\n/set server.libera.sasl_pass mypassword"},
    {"theme", "Settings", "Alone: the themes and the one in use. A name: uses it, in the console and the webchat. "
                          "available lists the community catalog's (github.com/gcanosa/isekur-themes, or general.theme_url): install puts one on the board and uses it, "
                          "update gets the catalog's newer version of the ones installed (or of the one named), remove takes one off. Each file is checked against the catalog's sha256; "
                          "they are kept in the board's flash (up to 24 KB together) and stay through an /update.",
     "/theme\n/theme nord\n/theme available\n/theme install amoled\n/theme update\n/theme remove amoled"},
    {"plugin", "Settings", "iSekur's plugins that are built in here: autoaway, preview (link previews), screensaver, twilight, autosort, awaylog, seen, remind, pmguard, pasteguard, push and more. Alone: a window with them; "
                           "enable and disable switch one; set changes its settings.",
     "/plugin\n/plugin enable autoaway\n/plugin set autoaway idle 20"},
    {"screensaver", "Settings", "Starts a screensaver in the console and the webchat; any key ends it. /plugin screensaver starts one by itself when idle.", "/screensaver matrix\n/screensaver stars"},
    {"twilight", "Settings", "Warmer colors at night, by the sun where you are: preview shows it now, off pauses it, auto follows the sun, a number fixes the warmth (Kelvin).",
     "/twilight preview\n/twilight off 60\n/twilight 3400\n/twilight auto"},
    {"awaylog", "Settings", "The awaylog plugin keeps your highlights and private messages while you're away or nothing is attached. When you're back: a summary in each network's console. "
                            "Alone: what came, again, in this tab (or so far, while you're still away); clear forgets it.", "/awaylog\n/awaylog clear"},
    {"seen", "Settings", "The seen plugin remembers talking, joins, parts, quits and nick changes in your channels (until a restart). /seen nick says when and where. "
                         "With seen.reply on, !seen nick said in a channel is answered there, once every 10 seconds at most.", "/seen bob"},
    {"remind", "Settings", "The remind plugin: a reminder after 10m, 1h30m, 2d, 1w or at 18:30, shown in the tab you set it in and the one you're on. Saved in flash: one that came due while the board was off shows when it starts. "
                           "Alone: the list; del n removes one.", "/remind 10m check the build\n/remind 18:30 call home\n/remind\n/remind del 2"},
    {"pmguard", "Settings", "The pmguard plugin holds private messages from people you haven't let through (20 lines each, 50 people): you're told once, and a notice goes back (pmguard.reply, off: none). "
                            "allow opens the query with what they said and lets them through from then on, show prints what is held, drop forgets it, deny holds them again, allowed lists who is let through. "
                            "People you /msg or /query are let through; services and notices always are.", "/pmguard\n/pmguard allow bob\n/pmguard show bob\n/pmguard allowed"},
    {"pasteguard", "Settings", "The pasteguard plugin sends a paste of pasteguard.lines lines or more (chat only) to a pastebin (pasteguard.service, paste.rs) and says the link. If the upload fails nothing is sent: "
                               "send says the lines as they are, retry tries again.", "/pasteguard retry\n/pasteguard send"},
    {"push", "Settings", "The push plugin sends your highlights and private messages to your phone while you're away or nothing is attached: ntfy (push.topic) or a Telegram bot (push.token, push.chat), "
                         "up to push.max a minute. test sends one now.", "/push test"},
    // ---- The board
    {"bug", "Board", "Shows where to report a bug (GitHub, or #iSekur on irc.sekurnet.org) and a line to copy into it: the version and the board. It sends nothing.", "/bug"},
    {"status", "Board", "The board: its address, memory, Wi-Fi, uptime and the time.", "/status"},
    {"sysinfo", "Board", "The board on one line: host, system, CPU, load, uptime, memory, flash, SD card, Wi-Fi, temperature (or the parts named). "
                         "-say sends it to this chat. sysinfo.parts and sysinfo.separator change it.", "/sysinfo\n/sysinfo cpu memory\n/sysinfo -say"},
    {"wifi", "Board", "Alone: the network the board is on. scan lists those around. A name and password joins one (kept). If it can't, the board opens its own "
                      "iSekur-XXXX network to set it up again (wifi.setup_ap).", "/wifi\n/wifi scan\n/wifi \"Home WiFi\" \"its password\""},
    {"web", "Board", "Alone: whether the webchat is on, its port and how many browsers are on it. stop closes it (the console goes on, with less memory and CPU in use), "
                     "start opens it again (both kept as web.enabled), restart closes and opens it. app: how to install the webchat as an app (a PWA) on a phone or a computer "
                     "(the device trusts the board's certificate once).", "/web\n/web stop\n/web start\n/web restart\n/web app"},
    {"bnc", "Board", "The bouncer, for other IRC clients (HexChat, irssi, a phone app): alone, whether it listens and who is on. start and stop (kept as bnc.enabled; stop drops "
                     "the clients), restart drops them and listens again. password asks, hidden, for a password of the bouncer's own, so the board's login isn't in every IRC client; "
                     "password off goes back to the board's login. Clients log in with PASS user/network:password, TLS on bnc.port. People you /ignore are ignored for them too "
                     "(/set bnc.ignore off: they aren't). A client that asks for causal.agency/passive (a logger, a notifier) doesn't count as you being there, so autoaway still marks you away; "
                     "/set server.name.bouncer_passive on makes the board itself such a client, of pounce or another iSekur.",
     "/bnc\n/bnc start\n/bnc password\n/bnc password off\n/bnc restart\n/bnc stop"},
    {"login", "Board", "The user and password for SSH and the webchat (kept as a hash). After a new one every browser has to log in again. SSH keys log in without the password: "
                       "ssh-copy-id user@board from your computer adds yours (the password once); keys lists them.", "/login admin a-long-password\n/login keys\n/login keys del 1"},
    {"log", "Board", "Logs channels and private chats to the SD card, only while one is in (never the board's own flash).", "/log on\n/log off"},
    {"upload", "Board", "Sends a file from the SD card (a path from the card's top, or /sdcard/...) to the file host the dropzone plugin uses (/plugin enable dropzone), in this chat; the link comes back as the plugin says. 5 MB at most. The webchat: /upload opens the file picker, or drop a file on the page.", "/upload photos/cat.jpg"},
    {"logs", "Board", "A window to browse and search the SD card's logs: networks, chats and days at the left, the day (or what a search found) at the right. / finds words, nick:alice only theirs; Enter searches every day of the channel or network picked in the tree. e hides or shows joins, parts, quits, nick, host and mode changes. The webchat has its own.", "/logs"},
    {"backup", "Board", "Settings, networks, passwords and the board's certificate in one file locked with the passphrase: to the SD card's backups folder, "
                        "and https://<board>/backup.isebak until the board restarts. The same format as iSekur's.", "/backup a passphrase I won't forget"},
    {"restore", "Board", "Puts a backup back and restarts: the file sent to https://<board>/restore.isebak, else the SD card's newest (or the one named). "
                         "An iSekur backup works too; the board keeps its own login and Wi-Fi when the backup has none.", "/restore a passphrase I won't forget\n/restore my passphrase isekur-20261215-101500.isebak"},
    {"update", "Board", "A new firmware: from update.url (this project's latest release unless you set another; its .bin with its .sha256), or sent to https://<board>/update. It asks first, and says the risk. The sha256, the chip and the project are checked "
                        "before it's written to the other slot; it's kept once it has run a minute, else the board goes back. rollback goes back by hand.",
     "/update\n/update now\n/update rollback"},
    {"reboot", "Board", "Restarts the board; the networks connect again by themselves.", "/reboot"},
    {"restart", "Board", "Leaves every network (with the message, else quit_message), then restarts the board. With a lock password it asks for it first.", "/restart\n/restart back in a minute"},
    {"exit", "Board", "Leaves every network (they stay off until /connect) and closes every SSH console. The board stays on, and the webchat and the bouncer with it. "
                      "With a lock password it asks for it first; Alt+D or /detach only closes this console.", "/exit\n/exit good night"},
    {"lock", "Board", "Locks the console and the webchat: only a password box shows until the lock password is typed (3 wrong ones wait a minute). "
                      "Alone: locks now (the first time it asks for a password first). on: sets or changes the password (the current one first); off: stops locking, after the password. "
                      "It locks by itself at startup, on every SSH attach, once nobody was on for 30 s, and after general.lock_idle minutes without a key. Alt+S locks too.",
     "/lock\n/lock on\n/lock off\n/set general.lock_idle 15"},
    {"save", "Board", "Writes the settings to the board's flash now (every change is written within a moment anyway).", "/save"},
    {"reload", "Board", "Reads the settings from the board's flash again and applies them: the theme, the webchat's look, the networks' new settings on their next /connect.", "/reload"},
    {"checkconf", "Board", "Lists the settings with a value the board can't use (an old setting, a theme that isn't here, a number out of range, as after a /restore).", "/checkconf"},
    {"about", "Board", "About iSekur: the version, and where it comes from.", "/about"},
    {"help", "Board", "Alone: every command, by group. A command: what it does, with examples. /guide is the first steps.", "/help\n/help join"},
    {"guide", "Board", "The first steps, a page at a time in the *guide tab: Left and Right (with the input line empty), or /guide next, prev, a page number. "
                       "off: it doesn't open at the first start any more.", "/guide\n/guide 3\n/guide next\n/guide off"},
};

static const HelpInfo* help_of(const std::string& n) {
    for (auto& h : HELP) if (n == h.name) return &h;
    return nullptr;
}
bool help_has(const std::string& n) { return help_of(n) != nullptr; }

static std::vector<std::string> parts(const std::string& s, char sep) {  // split(), without the empty ones
    std::vector<std::string> v;
    for (auto& x : split(s, sep)) if (!x.empty()) v.push_back(x);
    return v;
}

// does word i (0 = the first after "/cmd") take a nick? From the usage: "nick", "target", "[nick|mask ...]";
// "nick ..." repeats; a leading "[#channel]" is skipped when the first word isn't a channel ("/kick troll").
// web/index.html nickArg() is the same
bool nick_arg(std::string u, size_t i, const std::string& first) {
    u = u.substr(0, u.find(" | "));
    std::vector<std::string> t;
    for (auto w : parts(u, ' ')) {
        w.erase(0, w.find_first_not_of('['));
        while (!w.empty() && w.back() == ']') w.pop_back();
        bool rep = w.size() >= 3 && w.compare(w.size() - 3, 3, "...") == 0;
        if (rep) w.resize(w.size() - 3);
        if (!w.empty()) t.push_back(w);
        if (rep) t.push_back("...");
    }
    if (!t.empty() && t[0] == "#channel" && (first.empty() || (first[0] != '#' && first[0] != '&'))) t.erase(t.begin());
    if (i >= t.size()) { if (t.empty() || t.back() != "...") return false; i = t.size() - 1; }
    while (i > 0 && t[i] == "...") i--;
    const std::string& w = t[i];
    return w == "nick" || w == "target" || w.rfind("nick|", 0) == 0;
}

// ---- the field being typed: "/kick #chan al" is at nick in "[#channel] nick [reason]". web/index.html usageAt() is the same
struct UsageWord {
    size_t a, b;                    // where it is in the usage, brackets included
    std::vector<std::string> opts;  // "nick|mask": either
    std::vector<bool> lit;          // that one is typed as it is ("on"), it isn't a name for something ("nick")
    bool opt, open, rep;            // in brackets; what follows is inside its bracket ("[#channel [key]]"); "..."
    std::vector<UsageWord> args;    // of a "[-name name]"
};
struct UsageAlt { std::vector<UsageWord> pos, flags; };  // one of "add word | del word"

static const char* const IGNORE_TYPES = "-pcntidjkx";  // /ignore's: any of the letters, together

static std::vector<UsageAlt> usage_parse(const std::string& u) {
    static const std::set<std::string> NAMES = {"nick", "mask", "number", "name", "path", "N", "M", "text", "minutes", "topic", "item", "host", "target", "page", "station"};
    std::vector<UsageAlt> alts(1);
    int depth = 0, flag_in = -1;  // flag_in: inside a "[-name ...", the depth it closes at
    for (size_t i = 0; i < u.size();) {
        if (u[i] == ' ') { i++; continue; }
        if (u[i] == '|') { alts.emplace_back(), flag_in = -1, i++; continue; }
        size_t e = i;
        while (e < u.size() && u[e] != ' ' && !(u[e] == '|' && e > i && u[e - 1] == ']')) e++;  // "[play [station]|stop": another way there too
        UsageWord w{i, e, {}, {}, false, false, false, {}};
        std::string t = u.substr(i, e - i);
        i = e;
        int in = depth;
        for (char ch : t) depth += ch == '[' ? 1 : ch == ']' ? -1 : 0;
        w.opt = in > 0 || t[0] == '[', w.open = depth > in;
        while (t[0] == '[') t.erase(0, 1), w.a++;  // the word itself, not its brackets
        while (!t.empty() && t.back() == ']' && std::count(t.begin(), t.end(), ']') > std::count(t.begin(), t.end(), '[')) t.pop_back(), w.b--;
        if (t.size() >= 3 && t.compare(t.size() - 3, 3, "...") == 0) w.rep = true, t.resize(t.size() - 3);
        if (size_t br = t.find('['); br != std::string::npos) t.resize(br);  // "name[@network]"
        UsageAlt& alt = alts.back();
        if (t.empty()) {  // "nick ..."
            if (w.rep && !alt.pos.empty()) alt.pos.back().rep = true;
            continue;
        }
        if (w.rep && t.back() == '|') w.rep = false, t += '?';  // "VERSION|TIME|...": or anything else
        w.opts = parts(t, '|');
        bool flag = t[0] == '-', arg = flag_in >= 0 && !flag;
        for (auto& o : w.opts)
            w.lit.push_back((isalpha((unsigned char)o[0]) || o[0] == '-') && std::all_of(o.begin(), o.end(), [](unsigned char ch) { return isalnum(ch) || ch == '-'; }) &&
                            (flag || o == "del" || o == "here" || (w.opts.size() > 1 && (arg || !NAMES.count(o)))));
        if (flag) {
            if (w.open) flag_in = in;
            alt.flags.push_back(w);
        } else if (arg) alt.flags.back().args.push_back(w);
        else alt.pos.push_back(w);
        if (flag_in >= 0 && depth <= flag_in) flag_in = -1;
    }
    if (alts.size() > 1)  // a word that starts one of several ways says which: "del" in "add word | del word"
        for (auto& a : alts)
            if (!a.pos.empty() && a.pos[0].opts.size() == 1 && (a.flags.empty() || a.flags[0].a > a.pos[0].a))
                if (const std::string& o = a.pos[0].opts[0]; !NAMES.count(o) && std::all_of(o.begin(), o.end(), [](unsigned char ch) { return islower(ch); })) a.pos[0].lit[0] = true;
    return alts;
}

// o is what was typed, or (cur: still being typed) starts with it
static bool usage_is(const std::string& o, const std::string& w, bool cur) {
    std::string l = irc_lower(o), t = irc_lower(w);
    return cur ? l.rfind(t, 0) == 0 : l == t;
}
static bool usage_fits(const UsageWord& u, const std::string& w, bool cur) {
    if (w.empty()) return true;
    bool chan = w[0] == '#' || w[0] == '&';
    for (size_t i = 0; i < u.opts.size(); i++) {
        const std::string& o = u.opts[i];
        if (u.lit[i] ? usage_is(o, w, cur)
            : o[0] == '#' ? chan
            : o == "nick" ? !chan
            : o == "target" && u.opt ? w[0] != '+' && w[0] != '-'  // "/mode +o bob"
            : o == "N" || o == "M" || o == "number" || o == "minutes" || o == "port" ? std::all_of(w.begin(), w.end(), [](unsigned char ch) { return isdigit(ch); })
            : isdigit((unsigned char)o[0]) ? isdigit((unsigned char)w[0]) != 0
                                           : true)
            return true;
    }
    return false;
}

UsageAt usage_at(const std::string& usage, const std::string& args) {
    UsageAt out;
    auto alts = usage_parse(usage);
    auto W = parts(args, ' ');
    if (args.empty() || args.back() == ' ') W.push_back("");
    const std::string& now = W.back();
    auto mark = [&](const UsageWord& u) {
        if (std::pair<size_t, size_t> r{u.a, u.b}; std::find(out.at.begin(), out.at.end(), r) == out.at.end()) out.at.push_back(r);
        for (size_t i = 0; i < u.opts.size(); i++)
            if (u.lit[i] && usage_is(u.opts[i], now, true) && u.opts[i] != IGNORE_TYPES && std::find(out.opts.begin(), out.opts.end(), u.opts[i]) == out.opts.end()) out.opts.push_back(u.opts[i]);
    };
    auto walk = [&](const UsageAlt& a) {
        std::vector<UsageWord> pend;  // a -name's own words, still to come
        std::set<size_t> used;
        size_t at = 0;
        bool again = false;  // the word at `at` repeats, and was there already
        for (size_t k = 0; k < W.size(); k++) {
            const std::string& w = W[k];
            bool cur = k + 1 == W.size();
            if (!pend.empty()) {
                if (cur) mark(pend[0]);
                pend.erase(pend.begin());
                continue;
            }
            if (w[0] == '-') {
                bool is = false;
                for (auto& f : a.flags) {
                    bool hit = f.opts[0] == IGNORE_TYPES && w.find_first_not_of(IGNORE_TYPES) == std::string::npos;
                    for (auto& o : f.opts) hit = hit || usage_is(o, w, cur);
                    if (!hit || (cur && used.count(f.a))) continue;
                    is = true;
                    if (cur) mark(f);
                    else { used.insert(f.a), pend = f.args; break; }
                }
                if (is) continue;
            }
            size_t j = at + (again && !w.empty() && at + 1 < a.pos.size() && a.pos[at + 1].lit[0] && usage_fits(a.pos[at + 1], w, cur) ? 1 : 0);  // "item... [on|off]"
            while (j < a.pos.size() && a.pos[j].opt && !usage_fits(a.pos[j], w, cur)) j++;
            bool miss = j >= a.pos.size() || !usage_fits(a.pos[j], w, cur);
            if (miss) j = at;
            if (!cur) { again = j < a.pos.size() && a.pos[j].rep, at = again ? j : j + 1; continue; }
            if (j >= a.pos.size()) return;  // past the last: the rest of a text
            if (!w.empty()) {
                mark(a.pos[j]);
                out.bad = miss && std::all_of(a.pos[j].lit.begin(), a.pos[j].lit.end(), [](bool l) { return l; });
            } else for (; j < a.pos.size(); j++) {  // nothing typed yet: what may be left out, up to the first that must be there
                mark(a.pos[j]);
                if ((!a.pos[j].opt && !again) || a.pos[j].open) break;
                again = false;
            }
        }
    };
    size_t f = 0;  // the first word that is no -option says which way it is
    while (f + 1 < W.size() && W[f][0] == '-') f++;
    bool cur = f + 1 == W.size();
    auto takes = [&](const UsageAlt& a, bool lit) {
        if (W[f].empty() || W[f][0] == '-') return true;
        for (auto& p : a.pos) {
            for (size_t i = 0; i < p.opts.size(); i++)
                if (lit ? p.lit[i] && usage_is(p.opts[i], W[f], cur) : usage_fits(p, W[f], cur)) return true;
            if (!p.opt) break;
        }
        return false;
    };
    bool any = false;
    for (bool lit : {true, false})
        for (auto& a : alts)
            if ((cur ? !lit : !any) && takes(a, lit)) any = true, walk(a);
    if (!any && cur) for (auto& a : alts) walk(a);
    if (out.opts.size() == 1 && usage_is(out.opts[0], now, false)) out.opts.clear();  // typed out already
    return out;
}

const CmdInfo* find_command(const std::string& name) {
    std::string n = irc_lower(name);
    for (auto& c : COMMANDS) if (n == c.name || (!n.empty() && (" " + std::string(c.aliases) + " ").find(" " + n + " ") != std::string::npos)) return &c;
    return nullptr;
}

// /help is one line of several rows (badge_kind 'h'), as iSekur's: the screens give its marks the theme's colors, see help_rows
// (tui.cpp) and helpEl (index.html). B: a command; ARGS: what it takes, or an aside; HEAD: a heading; a tab: what follows it is a second column
#define ARGS "\x1d"
#define HEAD "\x1f"
static std::string usage(const std::string& name, const std::string& takes) { return B "/" + name + B + (takes.empty() ? "" : " " ARGS + takes + ARGS); }
static std::string marked(const std::string& s) {  // the /commands in a text, marked
    std::string out;
    for (size_t i = 0; i < s.size();) {
        size_t e = i + 1;
        if (s[i] == '/' && (!i || strchr(" (\"", s[i - 1]))) while (e < s.size() && isalnum((unsigned char)s[e])) e++;
        std::string w = s.substr(i, e - i);
        out += e > i + 1 && find_command(w.substr(1)) ? B + w + B : w;
        i = e;
    }
    return out;
}
// a command's details, a point for each sentence ("e.g. this" isn't an end, nor is one inside parentheses)
static std::vector<std::string> sentences(const std::string& s) {
    std::vector<std::string> out;
    size_t from = 0;
    int in = 0;
    for (size_t i = 0; i + 2 < s.size(); i++) {
        in += (s[i] == '(') - (s[i] == ')' && in);
        if (in || s[i] != '.' || s[i + 1] != ' ' || !(isupper((unsigned char)s[i + 2]) || strchr("/-[+\"", s[i + 2]))) continue;
        out.push_back(s.substr(from, i + 1 - from)), from = i + 2;
    }
    out.push_back(s.substr(from));
    return out;
}

void Core::help_cmd(Buffer* b, const std::string& args) {
    std::string n = irc_lower(trim(args)), text;
    if (!n.empty() && n[0] == '/') n = n.substr(1);
    auto row = [&](const std::string& t) { text += (text.empty() ? "" : "\n") + t; };
    if (n.empty()) {
        row(HEAD "iSekur commands" HEAD);
        row(B "/help" B " " ARGS "command" ARGS " says what one takes, with examples. New here? " B "/guide" B " walks you through the first steps");
        std::vector<std::string> groups;
        for (auto& h : HELP) if (std::find(groups.begin(), groups.end(), h.group) == groups.end()) groups.push_back(h.group);
        for (auto& g : groups) {
            row(""), row(HEAD + g + HEAD);
            for (auto& h : HELP) if (g == h.group) if (auto* c = find_command(h.name)) row("  " + usage(c->name, "") + "\t" + c->summary);
        }
        row("");
        row(ARGS "Anything else starting with / goes to the server as typed. // sends a line that starts with /" ARGS);
    } else if (const CmdInfo* c = find_command(n)) {
        row(usage(c->name, c->usage)), row(c->summary);
        std::string al;
        for (auto& a : split(c->aliases, ' ')) if (!a.empty()) al += (al.empty() ? "" : ", ") + usage(a, "");
        if (!al.empty()) row(ARGS "Also " ARGS + al);
        if (const HelpInfo* h = help_of(c->name)) {
            row("");
            auto v = sentences(h->details);
            for (auto& t : v) row((v.size() > 1 ? "• " : "") + marked(t));
            auto ex = split(h->examples, '\n');
            row(""), row(HEAD + std::string(ex.size() > 1 ? "Examples" : "Example") + HEAD);
            for (auto& e : ex) if (!e.empty()) row("  " B + e + B);
        }
    } else {
        std::string near;
        for (auto& c : COMMANDS) if (std::string(c.name).find(n) != std::string::npos) near += " /" + std::string(c.name);
        return print(b, LK::ERROR, "No such command: /" + n + (near.empty() ? " - /help lists them all. Unknown commands go to the server as typed" : ". Did you mean:" + near + "?"));
    }
    no_log = true, next_badge = 'h', print(b, LK::INFO, text), no_log = false;
}

// ---- /guide ----------------------------------------------------------------------------
// each page fits an 80x24 console (test.cpp checks it): a title, then lines of 76 columns at most
static const std::vector<std::vector<const char*>> PAGES = {
    {"Welcome to iSekur on the ESP32",
     "This board is an IRC client that never sleeps: it stays on the networks for",
     "you while you come and go, by SSH (this console) or the webchat in a browser.",
     "Both show the same tabs, live, at the same time.",
     "",
     "These pages walk you through the first steps. Turn them with Left and Right",
     "(while the input line is empty), or type /guide next and /guide prev.",
     "",
     "First, the nick people will see:",
     "    /set general.nick yournick",
     "and your real name, if you want one:",
     "    /set general.realname Your Name"},
    {"Connect to a network",
     "Add a network: it connects at once, and at every start after that.",
     "    /server irc.libera.chat 6697 -tls -name libera",
     "",
     "If you have an account there, the board logs in for you (SASL):",
     "    /set server.libera.sasl_user youraccount",
     "    /set server.libera.sasl_pass yourpassword",
     "    /reconnect",
     "",
     "/servers lists your networks, /disconnect and /connect switch one off and on.",
     "A network's tab (its name in the tab list) shows what the server says."},
    {"Channels and talking",
     "    /join #isekur          joins a channel and opens its tab",
     "    /list                  every channel there, busiest first",
     "    /autojoin snap         the channels you're in now, joined at every connect",
     "",
     "In a channel's tab, what you type goes to the channel. /me does an action,",
     "/msg nick text a private message, /query nick a private chat tab.",
     "",
     "Tab completes nicks, channels, commands and settings. Where the server is",
     "modern (IRCv3), /reply answers a message, /react puts an emoji on it, and",
     "a channel's history comes back when you join."},
    {"The console's keys",
     "    Alt+1..9, a click        go to that tab        Alt+A  the next with news",
     "    Alt+0                    the console, and back where you were",
     "    Alt+Up / Alt+Down        the tab before, after",
     "    Ctrl+R or /markall       marks every tab read",
     "    PgUp / PgDn, the wheel   scroll back           Up / Down  what you typed",
     "    Alt+O                    the other pane of /split",
     "    Alt+D or /detach         leave: iSekur stays connected",
     "",
     "While you type a command, what it takes shows above the line. /keys lists",
     "all the keys; /set general.mouse off gives the mouse back to your terminal.",
     "/split shows two tabs at once."},
    {"The webchat",
     "Open https://<the board's address> in a browser and log in with the same user",
     "and password as SSH. It is iSekur's own webchat: tabs, nicklist, themes,",
     "notifications, and it works on a phone too (add it to the home screen):",
     "swipe the chat for the next tab, the top bar for one with something new.",
     "",
     "The certificate is the board's own, so the browser warns once: accept it.",
     "    /web off               switches it off      web.port moves it",
     "",
     "A file dropped on the chat is uploaded to a file host and its link sent",
     "(/plugin for the built-in extras: autoaway, previews, screensaver, twilight)."},
    {"Other IRC clients through the board",
     "The board is a bouncer too (as ZNC): HexChat, irssi, WeeChat or a phone app",
     "can use its connections, and see what was said while they were away.",
     "    /set bnc.enabled on",
     "",
     "In the client: the board's address, port 6697, TLS on, and as server password",
     "    youruser/libera:yourpassword",
     "(the board's login and one of its networks). Modern clients can log in by",
     "SASL instead, and fetch the history themselves."},
    {"Settings and looks",
     "    /set                   every setting, by section, with what it does",
     "    /set general.timezone Europe/Madrid      the clock (from the network: NTP)",
     "    /theme                 the themes          /theme nord   use one",
     "    /plugin                autoaway, link previews, screensaver, twilight",
     "",
     "Everything is kept as you change it, in the board's own memory.",
     "/alias makes commands of your own, /perform runs some at every connect,",
     "/hilight adds words that light up as your nick does."},
    {"The SD card, backups and updates",
     "With an SD card in, the board can keep logs of channels and chats:",
     "    /set sd.pins 39,38,40   (the card's pins, once)   then   /log on",
     "The webchat's Logs window browses and searches them.",
     "",
     "    /backup a passphrase    settings, networks, passwords in one locked file",
     "    /restore a passphrase   puts it back (also a desktop iSekur's backup)",
     "    /update now             a new firmware, checked, with a way back",
     "",
     "/update asks \"yes\" first, and goes back by itself if the new one fails."},
    {"Safe, and when something goes wrong",
     "Use a long password for the login: SSH and the webchat lock out wrong guesses",
     "for a while. /e2e nick password encrypts a private chat with another iSekur.",
     "",
     "Nothing happens?            /rawlog shows every line to and from the server",
     "Can't connect?              /servers says why; try -tls, or port 6667 without",
     "The board in trouble?       /status and /sysinfo, then /reboot",
     "Lost the Wi-Fi?             the board opens its own iSekur-XXXX network:",
     "                            join it and open https://192.168.4.1",
     "",
     "/help lists every command; /help <command> explains one, with examples.",
     "That's all: /guide off and these pages won't open at the first start again."},
};
size_t guide_pages() { return PAGES.size(); }
const std::vector<const char*>& guide_page(size_t i) { return PAGES[i]; }

void Core::guide_cmd(Buffer* b, const std::string& args) {
    std::string a = irc_lower(trim(args));
    if (a == "off" || a == "on") {
        cfg["general"]["show_guide"] = a, save = true;
        return print(b, LK::INFO, a == "off" ? "The guide won't open at the first start (/guide still opens it)" : "The guide opens at the first start");
    }
    Buffer* g = find(nullptr, "*guide");
    if (!g) {
        if (bufs.size() >= MAX_BUFS) return print(b, LK::ERROR, "Too many tabs: /close some");
        g = open(nullptr, BT::QUERY, "*guide");
    }
    int n = (int)guide_at;
    if (a == "next") n++;
    else if (a == "prev") n--;
    else if (!a.empty() && a.find_first_not_of("0123456789") == std::string::npos) n = atoi(a.c_str()) - 1;
    else if (!a.empty()) return print(b, LK::ERROR, "/guide [next | prev | 1.." + std::to_string(PAGES.size()) + " | on | off]");
    guide_at = (size_t)std::clamp(n, 0, (int)PAGES.size() - 1);
    g->lines.clear(), ver++;
    if (cast) cast(web_lines(g, "lines", 0, 0));
    auto& p = PAGES[guide_at];
    print(g, LK::INFO, C_GROUP + std::string(p[0]) + R C_DIM "   (" + std::to_string(guide_at + 1) + " of " + std::to_string(PAGES.size()) + ")" R);
    for (size_t i = 1; i < p.size(); i++) print(g, LK::INFO, *p[i] ? p[i] : " ");
    print(g, LK::INFO, " ");
    print(g, LK::INFO, C_DIM + std::string(guide_at ? "← /guide prev   " : "") + (guide_at + 1 < PAGES.size() ? "/guide next →   " : "") + "/close closes it · /guide off: not at the first start" R);
    g->activity = 0;
    if (active != g) select(g);
}
