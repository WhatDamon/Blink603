NAME = Bridge
TYPE = APP
SRCS = bridge.cpp guest_link.cpp
LIBS = be device
OPTIMIZE = SOME
include /boot/develop/etc/makefile-engine
