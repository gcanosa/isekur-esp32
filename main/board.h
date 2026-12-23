// What the files that need the ESP32 share.
#pragma once
#include "irc.h"

extern Core core;
std::string kept(const char* key);                  // a text in NVS, "" if none
bool keep(const char* key, const std::string& v);   // only from a task with its stack in internal RAM: it writes flash
std::string random_bytes(size_t n);
std::string hash_password(const std::string& pw);
bool login_ok(const std::string& user, const std::string& pass, const std::string& ip, int* wait = nullptr, bool bnc = false);  // slow on purpose; not under core.mu. bnc: bnc.password_hash when there is one
std::string peer_ip(int fd);
bool spawn(void (*f)(void*), const char* name, size_t stack, void* arg, int prio = 5);  // a task with its stack in PSRAM; ends with finish()
void finish();

void net_start(std::shared_ptr<Server> s);  // net.cpp
void sd_start();                            // sd.cpp
bool fetch_file(const std::string& url, size_t cap, std::string& out);  // fetch.cpp
int fetch_post(const std::string& url, const std::string& text, std::string& out);  // fetch.cpp: the status
void ota_start();                                                       // ota.cpp: rollback's check, after boot
void ota_main();                                                        // ota.cpp: from the main loop: flash writes
void fetch_start();                         // fetch.cpp
void ssh_start();                           // ssh.cpp
extern std::string ssh_fingerprint;
std::vector<WifiNet> wifi_scan_now();         // main.cpp; blocks a few seconds
bool via_setup_net(int fd);                    // the socket came in on the setup network (iSekur-XXXX); QEMU: always
std::string net_state();                       // {"ip":..,"ssid":..} as JSON, for the setup page
void web_start(bool on);
void web_logout();  // a new login: every browser has to log in again
extern std::string web_ip, web_host;  // web.cpp: what the webchat's certificate names (main task sets them)
std::string web_state();                       // "port 443, 2 browsers" while it listens, ""
bool certificate(std::string& crt, std::string& key);  // web.cpp: the board's own, made once (writes flash: main task only)
extern std::string board_crt, board_key;               // that one, loaded at start: TLS client certificate (server.tls_cert)
extern std::string new_crt, new_key;  // what /restore brought, for board_cert_keep() to write
bool board_cert_check(const std::string& crt, const std::string& key);
void board_cert_keep();
void board_cert_load();                                // main task, before the networks start; sets core.cert_fp
void bnc_listen(int port, bool again = false);         // bnc.cpp; 0: stop; again: close and listen again
std::string bnc_state();                    // web.cpp
