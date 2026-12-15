cmake_minimum_required(VERSION 3.22)
# the version inside the image is iSekur's (main/irc.h), so /update can tell what a firmware is
file(STRINGS main/irc.h ver REGEX "#define ISEKUR_VERSION")
string(REGEX REPLACE ".*\"(.*)\".*" "\\1" PROJECT_VER "${ver}")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(isekur-esp32)
