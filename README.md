# iSekur for the ESP32-S3

A small iSekur IRC client that lives on the board and stays connected. You use it from two places, both showing the same session:

- **SSH**: `ssh <user>@<board>` opens the client in your terminal.
- **Webchat**: `https://<board>` serves iSekur's own webchat page.

All 48 iSekur themes are in the firmware, and the community catalog's ([isekur-themes](https://github.com/gcanosa/isekur-themes)) can be added: `/theme available` lists them, `/theme install amoled` puts one on (checked against the catalog's sha256, kept in flash, up to 24 KB together), `/theme update` gets their newer versions, `/theme remove amoled` takes one off. The webchat's theme picker shows the catalog's too, with their screenshots, and installs, updates and removes them. `general.theme_url` points at another catalog. There is no plugin system, but fourteen of iSekur's plugins are built in (below).

## The board

An ESP32-S3 with 16 MB of flash and 8 MB of octal PSRAM (N16R8). For other modules, change the flash size and PSRAM mode in `sdkconfig.defaults` and delete `sdkconfig`.

## Install a release

Unzip `isekur-esp32-n16r8.zip`. With [esptool](https://docs.espressif.com/projects/esptool/) (`pip install esptool`), on a new board:

    esptool --chip esp32s3 write-flash 0x0 new-board.bin

To update a board that already runs it and keep its settings (`new-board.bin` erases them):

    esptool --chip esp32s3 write-flash 0x20000 update.bin

## Build and flash

    . <esp-idf>/export.sh             # ESP-IDF 6.1 or later (tested with 6.1.1)
    idf.py build
    idf.py -p /dev/cu.usbmodemXXXX flash monitor

## First start

There is no default user or password: you set them here. Running `login` again changes them, and every browser has to log in again.

**With a phone or laptop:** the board opens its own Wi-Fi, `iSekur-XXXX` (open), while it has none to join. Join it and open https://192.168.4.1 (accept the certificate warning): the page asks for your login and lists the networks the board sees. Save, and it shows the board's new address. The setup network closes 2 minutes after the board is on your Wi-Fi.

**Or on the serial console** (UART0, the port labelled UART or COM):

    wifi "my network" "its password"
    login <user> <password>           # you choose both; 10 characters or more; for SSH and the webchat
    status                            # the address, and the SSH key's fingerprint

SSH and the webchat don't listen until there is a login. Then, from any of the three consoles:

    /server irc.example.org 6697 -tls -name example -nick <nick>
    /join #channel
    /theme dracula

Later, from any console: `/wifi` says where the board is, `/wifi scan` lists the networks, `/wifi "network" "password"` moves it. If its Wi-Fi is gone for 2 minutes the setup network opens again (`/set wifi.setup_ap off` stops that; then only a board with no Wi-Fi saved opens it), where SSH and the webchat ask for the login as usual. `/set wifi.ap_password` gives the setup network a password. Ports: `/set web.port 8443` moves the webchat at once, `/set ssh.port 2222` moves SSH at the next `/reboot`. `/login user password` changes the login. There is no default login, on purpose: a published default would open every board on its network that nobody set up.

`/help` lists the commands, `/set` the settings. `/detach` leaves SSH; the client stays connected.

## Built in, off until you turn them on

`/plugin` opens a window to turn them on and set them up, in the terminal (arrows, Space, Enter) and in the webchat (the plugin button). From the serial console: `/plugin enable twilight`, `/plugin set twilight location 52.52,13.40`.

| | Turn on | What it does |
|---|---|---|
| autoaway | `/set autoaway.enabled on` | Away when no terminal, webchat or bouncer client is on for `autoaway.grace` seconds (30), or after `autoaway.idle` minutes without a key. Back when you send a message or command. |
| preview | `/set preview.enabled on` | A card under links: with pictures and players in the webchat, as a line of text in the terminal. |
| screensaver | `/plugin enable screensaver` | Matrix, particles or stars after `screensaver.idle` minutes (10) without anyone. `/screensaver [name]` starts one now; any key ends it. |
| twilight | `/set twilight.enabled on` | Warmer colors at night. `/set twilight.location 52.52,13.40` follows the sun where you are, worked out on the board; without it, `twilight.start` to `twilight.end` in `general.timezone`. `/twilight preview` shows it. |
| eventshidemgr | `/plugin enable eventshidemgr` | Folds runs of joins, parts, quits and nick changes into one line (`eventshidemgr.joins`... choose which). Alt+E in the terminal, a click in the webchat, shows them. |
| dropzone | `/plugin enable dropzone` | Drop a file on a webchat tab, or paste a screenshot (up to 5 MB): it goes to litterbox.catbox.moe (the link lasts `dropzone.expire`, 72h), else uguu.se, and the link shows in your tab to copy, or is said there with `dropzone.action send`. The file is on that site, for anyone with the link. |
| autosort | `/plugin enable autosort` | Keeps the tabs in order: each network's together, its console first, then channels and chats A to Z. A tab you `/move` stays where you put it. |
| awaylog | `/plugin enable awaylog` | Keeps your highlights and private messages while you're away or nothing is attached (`awaylog.detached`); when you're back, a summary in each network's console and a pointer in the tab you're on. `/awaylog` shows it again, `/awaylog clear` forgets it. In memory: a restart forgets it. |
| seen | `/plugin enable seen` | `/seen nick` says when and where a nick was last seen (talking, joining, leaving, quitting, renaming), up to `seen.max` nicks, until a restart. With `seen.reply` on, `!seen nick` in a channel is answered there, once every 10 seconds. |
| remind | `/plugin enable remind` | `/remind 10m text`, `1h30m`, `2d`, `18:30`: shown in the tab you set it in and the one you're on. Saved in flash: one that came due while the board was off shows when it starts. `/remind` lists them, `/remind del n` removes one. |
| pmguard | `/plugin enable pmguard` | Holds private messages from people you haven't let through (you're told once; a notice goes back, `pmguard.reply`). `/pmguard allow nick` opens the query with what they said. People you `/msg` or `/query` are let through, services and notices always. The nick list's menu gets Allow PMs / Remove from PM list. |
| pasteguard | `/plugin enable pasteguard` | A paste of `pasteguard.lines` lines (3) or more into a channel or a query goes to a pastebin (`pasteguard.service`, paste.rs) and only its link is said; no "Send N lines?" question. If the upload fails nothing is sent: `/pasteguard send` or `retry`. |
| push | `/plugin enable push` | Your highlights and private messages to your phone while you're away or nothing is attached: ntfy (`push.topic`, no account) or a Telegram bot (`push.token`, `push.chat`), up to `push.max` a minute. `/push test` checks it. |

- The time comes from `general.ntp_server` (pool.ntp.org); `/status` says when it last came. Set your zone for the timestamps and twilight: `/set timezone Berlin` (or `Europe/Berlin`, or a POSIX rule).
- With preview on, the board asks each linked site for its page, so that site sees your address. It only uses https, and never asks anything inside your network. The pictures load in your browser from their own site.
- Twilight can't warm colors a theme leaves to your terminal (the `default` theme's chat text).

## Encrypted chats (/e2e)

The same as iSekur's, so the board and a full iSekur talk to each other:

    /e2e nick password          # asks nick; they answer with the same line and password
    /e2e #channel password      # everyone who types it in #channel reads the others
    /e2e off [nick|#channel]

Agree on the password some other way. Lines show a 🔒. The server only sees `+iSE2 ...`, but it still sees who talks to whom, and when. Making a key takes a few seconds on the board. The key of a channel in autojoin is kept, so a restart doesn't ask again; a private chat starts over. The terminal keeps no `/e2e` line in its history.

## Your nick

If your nick is in use when you connect you get `altnick` (or `nick_`), and the board takes yours back once it's free (`keep_nick`, on by default, per network too). `/ghost` has NickServ disconnect the old connection instead of waiting.

## Autojoin

A channel you join is added to its network's autojoin, and leaving it (`/part`, `/close`) removes it, so a restart rejoins where you were. `/set autojoin_sync off` stops that (turning it on again adds the channels already open), `/autojoin auto on|off` sets it for one network. `/autojoin` lists them, `/autojoin add|del [#channel [key]]` changes them, `/autojoin snap` writes what each network has open now (`snap here`: this network only).

## The console

While you type a command its usage shows above the line with the argument you are typing marked in it, and under it what fits there: the fixed words, channels, nicks, networks, aliases, plugins (with `/set `, the settings, their values and what they take). Tab, or Up/Down and Enter, or a click completes it, inside a word too. In a message Tab completes channels too, the one you're in first. Ctrl+Left and Ctrl+Right go by word. Tab on a nick offers the people you talk with first: those you named in your messages, then those who mentioned you, then those who spoke, then the rest by name (the webchat too). The mouse works: a click on a tab opens it and the wheel scrolls (Shift+drag still selects text; `/set general.mouse off` gives the mouse back to the terminal). `/keys` lists the keys, the same as the full iSekur's (Ctrl+N / Ctrl+P or Alt+↑ / Alt+↓ change tabs, Alt+← / Alt+→ go to the next server, Alt+1..9 to that tab, Alt+0 to the console and, there, back where you were, Ctrl+W closes a tab, Ctrl+L hides the nick list); `/keys set close_tab M-q` changes one, for the console and the webchat (`/help keys`).

Tabs are numbered from the first network: it is 1, whatever is above it, the console is 0 and the tabs under it (`*guide`) have none. `/win 12` goes to those past 9, and `/set tab_numbers off` hides the numbers in both tab lists.

The console's look, as in the full iSekur: `tab_bar_position left|right|top`, `tab_bar_width`, `nicklist_width`, `nick_width` (empty: the theme's), `colors 256` for a terminal without 24-bit color, `cursor blink|block|off`, `complete_suffix` (`:` gives "bob: "), `bell_notifications` (the terminal's bell for private messages, mentions and invites), `e2e_effect`, `cpu_levels` and `mem_levels` for `/statusbar`, `banner_mono`. A paste of several lines sends each as a message; more than `paste_confirm` lines (5) asks first.

On a phone, swipe the chat sideways for the next or previous tab, and the top bar for the next one with something new (`/set mobile_gestures off` stops that). Scrolled up, a ↓ button over the input line goes back to the newest message.

`/web` says whether the webchat is on and how many browsers use it; `/web stop` closes it (the console goes on, with less memory and CPU in use), `/web start` and `/web restart`.

`/statusbar up cpu mem temp lag` puts the board's uptime, load, free memory, temperature and the network's lag at the right of the status bar (`/statusbar off` takes them away). `/spoiler text` sends text hidden black on black (a click shows it in the webchat, `/reveal` in the console); `/sv` shows the version, `/sv -yes` shows it off.

`/help` lists every command by group; `/help <command>` explains it, with examples. What a command changed ("Saved...") is said in the first tab and for 4 seconds on the status bar, not in the chat you typed it in; errors and answers stay there. `/guide` is the first steps, page by page (Left and Right turn them); it opens by itself at the first start, until a network is added or `/guide off`.

`/split` shows a second tab next to the one you're in (the next tab, or `/split 3`, `/split #chan`): side by side on a wide window, one over the other on a narrow one (`/split side`, `/split stack`). Alt+O or a click in the other pane types there; `/unsplit` closes it.

## More commands

As in the full iSekur, a `/command` the board doesn't know goes to the server as typed, from a network's tab, with a `:` before the free text where the server needs one: `/kill nick reason`, `/gline`, `/kline`, `/rehash`, `/sajoin`, `/wallops`, `/chghost`... (`/help` has them under IRC operator). `/oper user` alone asks for the password, hidden and kept out of the history; `/umode +x` sets your own modes from any tab.

`/list` fills a `*channels` tab, as in the full iSekur: busiest first, `/list sort name|users` (again reverses), and a word typed in that tab filters by name or topic (`/list filter` alone shows all). On a very big network the board keeps the busiest 3000 or fewer, with topics cut to 160 bytes. In a `/rawlog` tab, what you type goes to the server as it is.

While you are an IRC operator (`+o` or `+s`), the server's notices and WALLOPS go to a `*snotices` tab, the network's first: each says what it is in front (CONNECT, EXIT, KILL, BAN, OPER, LINK, SPAM...), and the ones to act on (a failed `/oper`, a netsplit) light the tab up. Right click a nick there for Whois, Kill and G-line, or the tab to turn its colors off (`/set snotice_format off`). The answer to a command you typed shows where you typed it, on servers with labeled-response.

A network's tab has the name you gave it (`-name`, `/server rename`); one added without a name shows what the network calls itself. While it is down and trying again, a right click on its tab has Stop reconnecting (or `/disconnect`).

`/whois nick` comes as one block: a frame in the console, a card in the webchat; a theme that copies a client (irssi, weechat, bitchx, mirc...) words it as that client does (its `[formats] whois` and `whowas`). `/whowas nick` shows the same block for someone who left, one for each time they were here. `/topic` alone asks the server, so it says who set it and when.

- `/ignore nick` (this network) or `/ignore -w nick` (all of them), `/unignore`; the bouncer's clients don't hear them either (`/set bnc.ignore off` lets them); `/hilight add word` lights up lines with it (`*` works: `ger*`)
- `/notify add nick`: "nick is online" in the network's tab (MONITOR, or ISON once a minute)
- `/alias name /command && /command`, with `$1..$9`, `$1-`, `$*`, `$nick`, `$channel`, `$server`
- `/mute` and `/quiet [smart]` for one tab, `/grep [-all] text`, `/win N`, `/move N`, `/rawlog` (passwords hidden)
- `/sysinfo` shows the board on one line: name and address, iSekur and ESP-IDF versions, cores and clock, load per core since the last `/sysinfo`, memory and PSRAM, flash, SD card, Wi-Fi, chip temperature. `/sysinfo cpu memory` shows only those; `-say` sends it to the chat. `sysinfo.parts` and `sysinfo.separator` set the default
- `/perform`, `/autoconnect on|off`, `/servers`, `/cycle`, `/setname`, `/ctcp`; `/auth` logs in by SASL while connected
- `/register [email]` makes your nick an account where the server allows it (the password is asked for, hidden), `/verify account code` finishes it; then SASL logs you in
- `/fold` takes a network's channels, or the tabs under the console, out of the tab list (its tab shows `+N`), `/markall` (Ctrl+R) marks every tab read, `/bug` says how to report one, `/tabstats [-yes]` counts the tabs, `/typing` makes other people's messages type themselves out
- For ops: `/halfop`, `/kickban`, `/tempban nick minutes`, `/bans`, `/massop`, `/massvoice` and their `de` forms, `/masskick -yes`, `/lockdown`, `/unlock`, `/topicrotate minutes a | b`, `/chanstats`. Temp bans and topic rotation last while the board runs.

Settings of the full iSekur that are here too (`/set` shows them all): `part_message`, `ctcp_version`, `ctcp_time`, `ctcp_ping`, `own_nick_color` (your nick in a color no other nick has), `timestamp_align left|right`, `nicklist_side right|left`, `input_prompt off` (nothing left of the input line), `hilight_window` (a copy of what lights up, in the first tab), `rejoin_on_kick`, `invite_join`, `join_filter off|smart|all`, `activity all|messages|highlights` (which lines mark a tab; the lines still show), `sasl_fail_disconnect`, `pre_away`, the webchat's `web_font`, `web_font_size`, `web_tree_lines`, `web_tree_autohide`, `web_tree_width`, `web_unread_badge`, `web_tab_icons off` (no icon on each tab), `web_compact` (lines and lists closer together), `web_nick_grouping off` (the time and nick on every line), `mobile_gestures off` (no swipes on a phone), and `bnc.motd` for the bouncer's clients (`|` between lines). The ones that make sense for one network can be set per network too: `/set server.libera.rejoin_on_kick on`.

## Modern IRC (IRCv3)

Where the server offers them (Ergo, soju, Libera, InspIRCd...):

- **History**: a channel gets its last lines when you join (`server.history_fetch`, 50), and private chats that had news while the board was off come back (`CHATHISTORY`)
- **Replies and reactions**: `/reply [nick] text` answers the last message (shown as `↪ bob: "what he said"`), `/react 👍 [nick]`
- **Private answers in a channel**: a private message tagged with a channel (IRCv3 channel-context, a bot answering your command there) shows in that channel as `[only you]`; `/reply`, `/react` and `/redact` on it stay private
- **Netsplits in one line**: on servers with IRCv3 netsplit and netjoin batches, a split is one line per channel, `Netsplit hub <-> leaf: alice, bob quit`, and so is its end (`Netsplit over ... joined`)
- **Typing**: "bob is typing…" in the status line and the webchat; others see yours (`general.send_typing`)
- **Avatars**: on servers with IRCv3 metadata the webchat shows people's pictures. `/avatar https://...` sets yours (`/avatar off` takes it away, `/avatar nick` shows theirs). Your browser loads each picture from the site its owner chose, which sees your address; `/set avatars off` turns all of it off, `/set server.<name>.avatars off` on one network
- **Deleting**: `/redact [reason]` takes back your last message; deleted ones show as `[message deleted]` (the SD log keeps them)
- **Read markers**: a tab you read on the board counts as read on your other clients, and the other way round
- **Logins**: SASL SCRAM-SHA-256 is used where offered (the password never goes over the wire), else PLAIN. `/certfp` shows the board's own certificate: `/set server.<name>.tls_cert on` sends it (CertFP: `/msg NickServ CERT ADD <fingerprint>`), and `sasl_mech external` logs in by it alone
- **soju**: log in once to soju with your plain user name, and each network you have there becomes its own tab group (`<name>/libera`...), following what you add or delete in soju. With `/set server.<name>.bouncer_ignores on` (then reconnect) a plain `/ignore nick` is kept by soju, for every client you have there

## Bouncer

Other IRC clients (HexChat, irssi, WeeChat, a phone app) can use the board's connections, as with ZNC:

    /bnc start                  # TLS on bnc.port (6697), with the board's own certificate (the same as /set bnc.enabled on)
    /bnc password               # optional: a password of its own, asked for hidden, so IRC clients don't carry the board's login

In the client: the board's address, port 6697, TLS on (accept its certificate), and as the server password `user/network:password`, with the board's login and one of its networks (`/server` lists them; without `/network`, the first). A client gets that network's open channels and the last `bnc.replay` lines of each chat (50), with their times, then everything as it happens; what it says shows in the terminal and the webchat too, encrypted where `/e2e` is on. Three clients at a time; wrong passwords lock out as for SSH. `/bnc` shows who is on; `/bnc stop` and `/bnc restart` drop them, `/bnc password off` goes back to the board's login.

Clients that speak IRCv3 can log in by SASL PLAIN instead (user `user/network`, the board's password), and ask for `server-time`, `echo-message`, `batch`, `draft/chathistory` (then they fetch history themselves instead of getting the replay), `away-notify`, `account-notify`, `chghost`, `setname`. The bouncer listens on IPv6 as well as IPv4.

The board also works behind a bouncer of its own (ZNC, soju, iSekur's): `/server host port -tls -name x`, then `/set server.x.password user/network:password`. What you say from the bouncer's other clients shows here as yours. `/set server.x.bouncer_passive on` (pounce, iSekur's) connects the board without counting as you being there, so the bouncer still marks you away; a client of the board's own bouncer can ask for the same (`causal.agency/passive`).

## Updates over the network

    /update now          # asks "yes" (what happens, and the risk), then gets the latest release and its .sha256, checks them, writes it, starts it
    /set update.url https://.../isekur-esp32-n16r8.bin   # another place; the default is this project's latest release
    /update              # what is running, and from which slot
    /update rollback     # back to the firmware before

With `general.check_updates` on (it is), the board fetches `<update.url>.version` once a day and says in the first tab, `/about` and the webchat when a newer release is out; turn it off with `/set check_updates off` (nothing is fetched while `update.url` is empty, either).

Or open `https://<board>/update` (logged in to the webchat) and send the `.bin` from there. Before a byte is written the board checks the sha256, that it is an ESP32-S3 image and that it is isekur-esp32's; a firmware it already runs needs `/update force`. The new one goes to the other slot; it is kept once it has run a minute, and if it resets before that the board starts the old one again. Settings stay as they are. The first install, and `new-board.bin`, are still by cable (see above).

## Backup and restore

    /backup my long passphrase      # settings, networks, passwords, aliases, the board's certificate
    /restore my long passphrase     # puts it back and starts the board again

The file is locked with the passphrase (scrypt and AES-256-GCM, as `/e2e`); without the passphrase nobody can open it, you included. It goes to the SD card's `backups/` folder when there is one, and can be downloaded from `https://<board>/backup.isebak` (logged in) until the board restarts. `/restore` reads a file sent to the board first (`curl -k -b cookies -H "Origin: https://<board>" --data-binary @file.isebak https://<board>/restore.isebak`, logged in), else the SD card's newest, or `/restore <passphrase> name.isebak`.

It is the desktop iSekur's `.isebak` format: a board's backup restores in iSekur, and iSekur's here (its settings and passwords; plugins and themes are left out). The board's own login, Wi-Fi and SD pins are kept when the backup has none.

## Logs, on an SD card

Logs go only to an SD card, never the board's own flash, which would wear out and fill up. Tell the board how the card is wired, once:

    /set sd.pins 12,11,13,10    # an SPI card module: clk,mosi,miso,cs
    /set sd.pins 39,38,40       # a card slot on the SD bus: clk,cmd,d0

The card must be FAT (as cards come); it is never formatted. With a card in, `/log on` logs channels and private chats to `logs/<network>/<name>.YYYY-MM-DD.log`, the files iSekur writes, so its `/logs` reads a card put in a computer. The webchat's Logs window and `/logs` in the terminal browse and search them. Take the card out and logging stops until it is back; `/status` shows the card. `/set log_keep 30` (or `2w`, `6m`, `1y`) deletes the days older than that; the default, 0, keeps them all. A tab you open again starts with the last `log_history` lines of its log (100 by default, `--- end of log history ---` marks where they stop). `/logs` in the console also has `c` (a calendar of the chat's days) and `d` / `D` (delete a day, a chat, a network, or everything, after a y/n and the lock password when locking is on); `/upload <file on the card>` sends a file to the dropzone's file host.

Per network: `server.<net>.cap off` skips CAP negotiation, `auto_identify off` leaves SASL and NickServ to your `perform`, `join_wait` holds the channels until the hidden host (+x) is set, `encoding` reads and writes a legacy charset (iso-8859-1, -2, -9, -15, windows-1250, -1251, -1252, koi8-r). A server that offers STS gets TLS on its port at once, and the policy is kept for as long as it says (`store.sts`).

## Good to know

- The webchat's certificate is made by the board, so the browser warns the first time. Without a trusted certificate, browsers also refuse the page's service worker, which its notifications need.
- IRC servers' certificates are checked. For a self-signed one: `/set server.<name>.tls_verify false`.
- Five wrong passwords lock that address out for a minute, then two, four... up to an hour.
- `/lock` locks the console and the webchat behind a password of their own (the first time it asks for one; `/lock on` changes it, `/lock off` stops): only a password box shows, and the webchat gets nothing of the session, until it is typed. It locks by itself at startup, on every SSH attach, once nobody was on for 30 s, and after `general.lock_idle` minutes without a key; Alt+S locks too. `/exit` and `/restart` ask for it as well.
- `/save` writes the settings to flash now, `/reload` reads them back, `/checkconf` lists values the board can't use (after a `/restore`, say). `/exit [message]` leaves every network and closes the SSH consoles; `/restart [message]` leaves them and restarts the board.
- Wi-Fi, IRC and key secrets are in the flash unencrypted (the login password is stored as a hash). Whoever has the board can read them, unless you turn on ESP-IDF's flash and NVS encryption.
- It is meant for your own network. If you need it from outside, use a VPN.
- `/set power_save on`: the CPU drops to 80 MHz when idle and the Wi-Fi sleeps between beacons. Less power and heat; replies can come a few tenths of a second later. Off by default.
- Limits: 6 networks, 40 tabs, 3 SSH sessions. Lines are kept in memory only: a restart clears them.

## Tests

    make -C test        # the client's core, on this computer, with the sanitizers
    tools/qemu.sh       # the whole firmware in the emulator: ssh -p 2222 localhost, https://localhost:8443

## Licence

GPL-3, as iSekur (`LICENSE`). The SSH server is libssh (LGPL-2.1), fetched by the build.
