set(gen "${CMAKE_CURRENT_BINARY_DIR}")
idf_component_register(SRCS "main.cpp" "net.cpp" "ssh.cpp" "web.cpp" "fetch.cpp" "sd.cpp" "core.cpp" "extra.cpp" "plugins.cpp" "logs.cpp" "emoji.cpp" "e2e.cpp" "bouncer.cpp" "cmds.cpp" "keys.cpp" "ircv3.cpp" "backup.cpp" "update.cpp" "help.cpp" "ota.cpp" "bnc.cpp" "text.cpp" "tui.cpp" "webmsg.cpp" "snotice.cpp"
                       INCLUDE_DIRS "."
                       EMBED_FILES "../web/favicon-32.png" "../web/icon-192.png" "../web/icon-512.png" "../web/icon-maskable-512.png" "../web/apple-touch-icon.png" "${gen}/index.html.gz" "${gen}/themes.txt"
                       PRIV_REQUIRES console esp_wifi esp_netif esp_event esp_eth esp_timer nvs_flash mbedtls lwip esp-tls esp_http_client fatfs esp_driver_sdmmc esp_driver_sdspi sdmmc esp_https_server esp_pm esp_driver_tsens app_update spi_flash)

# the webchat page gzipped, the themes in one file
file(GLOB themes "${CMAKE_CURRENT_SOURCE_DIR}/../themes/*.theme")
idf_build_get_property(python PYTHON)
add_custom_command(OUTPUT "${gen}/index.html.gz" "${gen}/themes.txt"
                   COMMAND ${python} "${CMAKE_CURRENT_SOURCE_DIR}/../tools/pack.py" "${CMAKE_CURRENT_SOURCE_DIR}/.." "${gen}"
                   DEPENDS ../tools/pack.py ../web/index.html irc.h ${themes} VERBATIM)
add_custom_target(isekur_assets DEPENDS "${gen}/index.html.gz" "${gen}/themes.txt")
add_dependencies(${COMPONENT_LIB} isekur_assets)
target_link_options(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_panic_handler")  # main.cpp: the last crash, shown after the restart
set_source_files_properties(e2e.cpp PROPERTIES COMPILE_OPTIONS "-O2")  # scrypt: seconds of hashing, speed over size
