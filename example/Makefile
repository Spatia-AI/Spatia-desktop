# make [WB=wv2|wkgtk|wkweb] [CC=gcc|clang]
#
# Every .c of this directory becomes a program linked with ../lib/libspatia-desktop.a
# WB must be the driver the library was built with. On Windows the program needs WebView2Loader.dll
# next to it or in PATH

CC     := $(shell command -v gcc || command -v clang || command -v cc)
CFLAGS := -O2 -std=c11 -Wall -Wextra

ifneq ($(findstring _NT,$(shell uname -s)),)
   WB  ?= wv2
   EXE  = .exe
   GUI  = -mwindows
   LIBS = -lole32 -lshlwapi -luser32 -luuid
else ifeq ($(shell uname -s),Darwin)
   WB  ?= wkweb
   LIBS = -framework Cocoa -framework WebKit
else
   WB  ?= wkgtk
   LIBS = $(shell pkg-config --libs gtk4 webkitgtk-6.0)
endif

PROGRAMS = $(patsubst %.c,%$(EXE),$(wildcard *.c))

all: $(PROGRAMS)

%$(EXE): %.c ../lib/libspatia-desktop.a
	$(CC) $(CFLAGS) $(GUI) -I../include $< -o $@ -L../lib -lspatia-desktop $(LIBS)

# The model of chat.c works in its own thread
chat$(EXE): LIBS += -pthread

.PHONY: all
