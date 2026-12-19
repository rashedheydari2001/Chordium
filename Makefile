CC       ?= gcc
TARGET   = chordium
PKGS     = gtk4 libadwaita-1 gstreamer-1.0 gstreamer-audio-1.0 gstreamer-pbutils-1.0 gio-2.0
SRC      = $(wildcard src/*.c)
CFLAGS  += -Wall -Wextra -Wno-deprecated-declarations -Wno-missing-field-initializers -g -O2 $(shell pkg-config --cflags $(PKGS))
LDFLAGS += $(shell pkg-config --libs $(PKGS)) -lm

PREFIX  ?= /usr/local

$(TARGET): $(SRC) $(wildcard src/*.h)
	$(CC) $(CFLAGS) -o $@ $(SRC) $(LDFLAGS)

install: $(TARGET)
	install -Dm755 $(TARGET) $(DESTDIR)$(PREFIX)/bin/$(TARGET)
	install -Dm644 data/org.example.Chordium.desktop $(DESTDIR)$(PREFIX)/share/applications/org.example.Chordium.desktop

clean:
	rm -f $(TARGET)

.PHONY: clean install
