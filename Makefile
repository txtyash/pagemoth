VERSION = 0.1.0
PREFIX ?= /usr/local
BINDIR = $(DESTDIR)$(PREFIX)/bin
DATADIR = $(DESTDIR)$(PREFIX)/share
PKG_CONFIG ?= pkg-config
CFLAGS ?= -O2 -g

ifeq ($(filter clean install uninstall,$(MAKECMDGOALS)),)
ifneq ($(shell $(PKG_CONFIG) --exists sdl3 && echo yes),yes)
$(error SDL3 was not found. See "Installing" in README.md)
endif
endif

# Some distributions ship MuPDF without a pkg-config file.
MUPDF_CFLAGS ?= $(shell $(PKG_CONFIG) --cflags mupdf 2>/dev/null)
MUPDF_LIBS ?= $(shell $(PKG_CONFIG) --libs mupdf 2>/dev/null || echo -lmupdf)

ALL_CFLAGS = -std=gnu11 -Wall -Wextra -Wshadow -Wno-unused-result $(CFLAGS) \
	-DAPP_VERSION='"$(VERSION)"' -DASSET_DIR='"$(CURDIR)/assets"' \
	$(shell $(PKG_CONFIG) --cflags sdl3 2>/dev/null) $(MUPDF_CFLAGS) $(EXTRA_CFLAGS)
ALL_LIBS = $(shell $(PKG_CONFIG) --libs sdl3 2>/dev/null) $(MUPDF_LIBS) -lm $(LDLIBS)

SRC = $(wildcard src/*.c)
OBJ = $(SRC:src/%.c=build/%.o)
LIB_OBJ = $(filter-out build/main.o,$(OBJ))

all: build/pagemoth

build/pagemoth: $(OBJ)
	$(CC) $(LDFLAGS) -o $@ $(OBJ) $(ALL_LIBS)

build/%.o: src/%.c src/pagemoth.h Makefile
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(ALL_CFLAGS) -c -o $@ $<

build/gfx.o: assets/Inter-Regular.ttf assets/Inter-SemiBold.ttf

build/unit: tests/unit.c $(LIB_OBJ)
	$(CC) $(CPPFLAGS) $(ALL_CFLAGS) $(LDFLAGS) -Isrc -o $@ tests/unit.c $(LIB_OBJ) $(ALL_LIBS)

check: build/unit
	./build/unit

install: build/pagemoth
	install -Dm755 build/pagemoth $(BINDIR)/pagemoth
	install -Dm644 data/pagemoth.desktop $(DATADIR)/applications/pagemoth.desktop
	install -Dm644 data/pagemoth.svg $(DATADIR)/icons/hicolor/scalable/apps/pagemoth.svg
	install -Dm644 data/pagemoth.1 $(DATADIR)/man/man1/pagemoth.1
	install -Dm644 data/config.example $(DATADIR)/doc/pagemoth/config.example
	install -Dm644 data/pagemoth.fish $(DATADIR)/fish/vendor_completions.d/pagemoth.fish
	install -Dm644 data/pagemoth.bash $(DATADIR)/bash-completion/completions/pagemoth
	install -Dm644 data/_pagemoth $(DATADIR)/zsh/site-functions/_pagemoth

uninstall:
	rm -f $(BINDIR)/pagemoth $(DATADIR)/applications/pagemoth.desktop $(DATADIR)/icons/hicolor/scalable/apps/pagemoth.svg \
		$(DATADIR)/man/man1/pagemoth.1 $(DATADIR)/doc/pagemoth/config.example $(DATADIR)/fish/vendor_completions.d/pagemoth.fish \
		$(DATADIR)/bash-completion/completions/pagemoth $(DATADIR)/zsh/site-functions/_pagemoth

clean:
	rm -rf build

.PHONY: all check install uninstall clean
