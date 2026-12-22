cmake_minimum_required(VERSION 3.22)
# the version inside the image is iSekur's (main/irc.h), so /update can tell what a firmware is
file(STRINGS main/irc.h ver REGEX "#define ISEKUR_VERSION")
string(REGEX REPLACE ".*\"(.*)\".*" "\\1" PROJECT_VER "${ver}")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(isekur-esp32)
# a version bump alone has to reconfigure, or the image keeps the old number
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS main/irc.h)
