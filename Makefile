CC       ?= gcc
COMMON    = src/track.c src/player.c src/library.c src/lyrics.c src/mpris.c
GUI_SRC   = src/main.c src/app.c $(COMMON)
CLI_SRC   = cli/cli.c $(COMMON)
GUI_PKGS  = gtk4 libadwaita-1 gstreamer-1.0 gstreamer-audio-1.0 gstreamer-pbutils-1.0 gio-2.0
CLI_PKGS  = glib-2.0 gobject-2.0 gio-2.0 gio-unix-2.0 gstreamer-1.0 gstreamer-audio-1.0 gstreamer-pbutils-1.0
BASEFLAGS = -Wall -Wextra -Wno-deprecated-declarations -Wno-missing-field-initializers -g -O2
CLI_NC_C  = $(shell pkg-config --cflags ncursesw 2>/dev/null)
CLI_NC_L  = $(shell pkg-config --libs ncursesw 2>/dev/null || echo -lncursesw)

PREFIX   ?= /usr/local

all: chordium chordium-cli
gui: chordium
cli: chordium-cli

chordium: $(GUI_SRC) $(wildcard src/*.h)
	$(CC) $(BASEFLAGS) $(CFLAGS) $(shell pkg-config --cflags $(GUI_PKGS)) -o $@ $(GUI_SRC) $(shell pkg-config --libs $(GUI_PKGS)) -lm $(LDFLAGS)

chordium-cli: $(CLI_SRC) $(wildcard src/*.h)
	$(CC) $(BASEFLAGS) $(CFLAGS) -Isrc $(shell pkg-config --cflags $(CLI_PKGS)) $(CLI_NC_C) -o $@ $(CLI_SRC) $(shell pkg-config --libs $(CLI_PKGS)) $(CLI_NC_L) -lm $(LDFLAGS)

install: all
	install -Dm755 chordium $(DESTDIR)$(PREFIX)/bin/chordium
	install -Dm755 chordium-cli $(DESTDIR)$(PREFIX)/bin/chordium-cli
	install -Dm644 data/org.example.Chordium.desktop $(DESTDIR)$(PREFIX)/share/applications/org.example.Chordium.desktop
	for s in 512 256 128 64 48; do \
	  install -Dm644 data/icons/hicolor/$${s}x$${s}/apps/org.example.Chordium.png $(DESTDIR)$(PREFIX)/share/icons/hicolor/$${s}x$${s}/apps/org.example.Chordium.png; \
	done
	for n in chordium-equalizer-symbolic chordium-speed-symbolic; do \
	  install -Dm644 data/icons/hicolor/scalable/actions/$$n.svg $(DESTDIR)$(PREFIX)/share/icons/hicolor/scalable/actions/$$n.svg; \
	done
	-gtk-update-icon-cache -q -t $(DESTDIR)$(PREFIX)/share/icons/hicolor 2>/dev/null

clean:
	rm -f chordium chordium-cli

.PHONY: all gui cli install clean
