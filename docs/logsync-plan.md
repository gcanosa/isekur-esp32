# Remote logs ("logsync"): a plan, nothing built yet

Status: **idea, to think over.** No code has been written. Decisions to confirm are at the end.

## The problem

`/logs` needs an SD card. A board without one can't log. A VPS running iSekur would rather not write logs locally either.
Idea: a small storage daemon that iSekur clients (desktop and ESP32) write logs to, as a plugin, with a user, a device ID
and a secret, and with the data encrypted.

## What the board allows

- `partitions.csv` has no data partition. Adding one means a cable reflash for everybody (OTA can't change the table).
  So a board without SD can only buffer in **RAM**.
- With SD, the log files (`<card>/logs/<net>/<name>.YYYY-MM-DD.log`) already are a buffer.
- Today `log_flush()` (`main/logs.cpp`, called every second from `extra.cpp`) discards lines when there is no `log_dir`.
  That is the hook point.
- A TLS handshake on the board costs a few seconds of CPU and tens of KB of RAM: send in batches, over one connection.

## One rule for every client

**Keep lines until the daemon confirms it stored them.** Only the buffer differs:

| Client | Buffer |
|---|---|
| ESP32 without SD | RAM ring, about 64 KB. When full it drops the oldest lines and writes a "N lines lost" marker. |
| ESP32 with SD | The log files plus a small state file with the bytes of each file already sent (a watermark). |
| Desktop / VPS | The same watermark over the log files, or a spool file deleted after the daemon confirms (diskless VPS). |

On the desktop don't delete local logs after sending: keep them as a cache and send only what's new. `log_keep` already prunes.

## When to send

First of: 16 KB pending; 5 min since the last send (configurable, and also the most lost on a power cut of a board
without SD); a clean event (`/quit`, restart, OTA update, Wi-Fi drop). Desktop: 15 min or more.
Daemon unreachable: back off 1, 2, 4 ... 30 min. One upload at a time (as `fetch.cpp`), so it doesn't fight the webchat
and the bouncer for RAM.

## Encryption: on the client, so the daemon only sees ciphertext

Encrypting only on the server puts the key next to the data, so it's just disk encryption.

- Key: `scrypt(passphrase)` (the code is already in `e2e.cpp`), then HKDF into an encryption key and an ID key.
- Segment = `AES-256-GCM(deflate(meta + log text))`. The log text is the existing `log_fmt` lines, so a restore recreates
  files that iSekur's `/logs` already reads.
- The device and the blob ID go in the GCM associated data: the server can't swap blobs between files unnoticed.
- Blob ID = `HMAC(idkey, device|stream|n)`: the server never sees network names, channel names or dates. They sit in the
  encrypted header.
- The server still learns blob count, sizes and upload times.
- Deterministic IDs make retries safe: a 409 "already exists" counts as stored.
- The passphrase is never sent. The derived key is kept in the client's settings, like its other secrets.
- `/e2e` chat lines are logged in plaintext today: add an option to skip them (`logsync.e2e off`).

## Login

The admin command on the daemon creates `user` and a per-device **token** (256 random bits, revocable on its own, sent as
a Bearer header over HTTPS, stored on the server only as SHA-256). A password buys nothing here and is awkward to type on
an ESP32. Two roles:

- **writer** (board, VPS): PUT its own blobs only; can't overwrite or delete, so a hijacked board can't wipe history.
- **reader** (desktop): list, GET, delete.

Settings on a client: `logsync.url`, `logsync.user`, `logsync.device`, `logsync.token`, `logsync.interval`, `logsync.pin`.

## The daemon (`logd`)

- Go, one static binary, about 300 lines; Let's Encrypt through `autocert`. Own repo (the desktop uses it too).
- Endpoints: `PUT /v1/{user}/{device}/{id}` (create only), `GET` a blob, `GET` a list with a cursor.
- Hardening: ID must match 64 hex characters; body cap 256 KB; per-device quota; per-IP lockout on failed tokens;
  unprivileged user under systemd; retention by upload time.
- Board trust: `esp_crt_bundle` (as `fetch.cpp`), or `logsync.pin` (a certificate hash) for a LAN or self-signed server.
- A stock WebDAV server (PUT/GET) could stand in for the daemon in version 1, minus listing.

## In the clients

- Board: a built-in plugin in the style of `plugins.cpp`, off until `/set logsync.enabled on`. `log_flush()` also copies
  lines to the spool. `/set general.log on` stops refusing when logsync is configured.
- Desktop: a Lua plugin that ships the new part of each log file.
- Both implement one spec, `LOGSYNC.md` (segment format, KDF, ID derivation) with fixed **test vectors**, checked by the
  board's host tests (`test/test.cpp`), the same way `/e2e` stays compatible between the two.

## Known limits

- A board without SD loses up to one interval of lines on a power cut.
- The server can't search. Restore and search locally with `log_find`.
- Deleting the *tail* of the history is undetectable; deleting a middle segment shows as a gap in the sequence.
- Version 1 keeps the key on the board: a stolen board with a reader token could read old logs.

## Order of work

1. `LOGSYNC.md` spec and test vectors.
2. `logd` plus a restore command (`logd get`).
3. Board plugin.
4. Desktop plugin.
5. Later, if wanted: browsing remote logs in the board's webchat; public-key mode (the board holds only an X25519 public
   key, like `age`, so it can write but never decrypt; stronger, more code on both sides).

## Decisions to confirm

- Go for the daemon? (default: yes)
- Symmetric key in version 1, or public-key from the start? (default: symmetric)
- Board write-only in version 1, reading only on the desktop? (default: yes)
- Is 5 min the right default interval for a board without SD?
