# iSekur for the ESP32-S3

A small iSekur IRC client that lives on the board and stays connected. You use it from two places, both showing the same session:

- **SSH**: `ssh <user>@<board>` opens the client in your terminal.
- **Webchat**: `https://<board>` serves iSekur's own webchat page.

All 46 iSekur themes are in the firmware. There are no plugins.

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

There is no default user or password: you set them here. Running `login` again changes them.

On the serial console (UART0, the port labelled UART or COM):

    wifi "my network" "its password"
    login <user> <password>           # you choose both; 10 characters or more; for SSH and the webchat
    status                            # the address, and the SSH key's fingerprint

SSH and the webchat don't listen until there is a login. Then, from any of the three consoles:

    /server irc.example.org 6697 -tls -name example -nick <nick>
    /join #channel
    /theme dracula

`/help` lists the commands, `/set` the settings. `/detach` leaves SSH; the client stays connected.

## Good to know

- The webchat's certificate is made by the board, so the browser warns the first time. Without a trusted certificate, browsers also refuse the page's service worker, which its notifications need.
- IRC servers' certificates are checked. For a self-signed one: `/set server.<name>.tls_verify false`.
- Five wrong passwords lock that address out for a minute, then two, four... up to an hour.
- Wi-Fi, IRC and key secrets are in the flash unencrypted (the login password is stored as a hash). Whoever has the board can read them, unless you turn on ESP-IDF's flash and NVS encryption.
- It is meant for your own network. If you need it from outside, use a VPN.
- Limits: 4 networks, 40 tabs, 3 SSH sessions. Lines are kept in memory only: a restart clears them.

## Tests

    make -C test        # the client's core, on this computer, with the sanitizers
    tools/qemu.sh       # the whole firmware in the emulator: ssh -p 2222 localhost, https://localhost:8443

## Licence

GPL-3, as iSekur (`LICENSE`). The SSH server is libssh (LGPL-2.1), fetched by the build.
