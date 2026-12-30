VERSION = $(shell cat VERSION)
PREFIX ?= /usr/local
BINDIR = $(DESTDIR)$(PREFIX)/bin
DATADIR = $(DESTDIR)$(PREFIX)/share
PKG_CONFIG ?= pkg-config
CFLAGS ?= -O2 -g

# BUNDLED=1  link the pinned static libraries from scripts/build-deps.sh
# SANITIZE=1 AddressSanitizer and UndefinedBehaviorSanitizer
# WERROR=1   warnings fail the build (CI sets it)
BUILD ?= build
WARNINGS = -Wall -Wextra -Wshadow -Wno-unused-result -Wstrict-prototypes -Wformat=2 -Wno-format-nonliteral
ifeq ($(WERROR),1)
WARNINGS += -Werror
endif
ifeq ($(SANITIZE),1)
BUILD = build/san
SAN = -fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer
endif

# (the Windows resource rule comes first in the file but is not the goal)
.DEFAULT_GOAL := all

ifeq ($(OS),Windows_NT)
EXE = .exe
# Paths the Windows-native assembler and resource compiler understand.
ROOT := $(shell cygpath -m "$(CURDIR)")
else
ROOT := $(CURDIR)
endif

ifeq ($(filter clean install uninstall,$(MAKECMDGOALS)),)
ifeq ($(BUNDLED),1)
ifeq ($(wildcard deps/prefix/lib/libmupdf.a),)
$(error Run scripts/build-deps.sh first)
endif
# (make before 4.4 does not pass exported variables to $(shell ...))
BUNDLED_PC := PKG_CONFIG_PATH="$(CURDIR)/deps/prefix/lib/pkgconfig" $(PKG_CONFIG)
SDL_CFLAGS := $(shell $(BUNDLED_PC) --cflags sdl3)
SDL_LIBS := $(shell $(BUNDLED_PC) --static --libs sdl3)
MUPDF_CFLAGS := -Ideps/prefix/include
MUPDF_LIBS := -Ldeps/prefix/lib -lmupdf -lmupdf-third
# Tesseract is C++; its English data travels inside the program.
MUPDF_LIBS += $(if $(filter Darwin,$(shell uname -s)),-lc++,-lstdc++)
MUPDF_CFLAGS += -DOCR_DATA='"$(ROOT)/deps/prefix/share/tessdata/eng.traineddata"'
# Open English WordNet travels inside it too.
DICT_ZIP ?= $(ROOT)/deps/prefix/share/dict/oewn2024.zip
else
ifneq ($(shell $(PKG_CONFIG) --exists sdl3 && echo yes),yes)
$(error SDL3 was not found. See "Installing" in README.md)
endif
SDL_CFLAGS := $(shell $(PKG_CONFIG) --cflags sdl3)
SDL_LIBS := $(shell $(PKG_CONFIG) --libs sdl3)
# Some distributions ship MuPDF without a pkg-config file.
MUPDF_CFLAGS ?= $(shell $(PKG_CONFIG) --cflags mupdf 2>/dev/null)
MUPDF_LIBS ?= $(shell $(PKG_CONFIG) --libs mupdf 2>/dev/null || echo -lmupdf)
endif
endif

# The dictionary to build in; a build without one has no definitions.
ifneq ($(DICT_ZIP),)
MUPDF_CFLAGS += -DDICT_DATA='"$(DICT_ZIP)"'
endif

ALL_CFLAGS = -std=gnu11 $(WARNINGS) $(CFLAGS) $(SAN) \
	-DAPP_VERSION='"$(VERSION)"' -DASSET_DIR='"$(ROOT)/assets"' \
	$(SDL_CFLAGS) $(MUPDF_CFLAGS) $(EXTRA_CFLAGS)
ALL_LIBS = $(MUPDF_LIBS) $(SDL_LIBS) -lm $(LDLIBS)

SRC = $(wildcard src/*.c)
OBJ = $(SRC:src/%.c=$(BUILD)/%.o)
LIB_OBJ = $(filter-out $(BUILD)/main.o,$(OBJ))

ifeq ($(OS),Windows_NT)
RES = $(BUILD)/pagemoth.res.o
# A self-contained GUI executable: no console window, no MinGW DLLs.
APP_LDFLAGS = -mwindows -static
ALL_LIBS += -lstdc++ -lcomdlg32 -lgdi32 -lws2_32
$(RES): data/windows/pagemoth.rc data/windows/pagemoth.manifest data/windows/pagemoth.ico VERSION
	@mkdir -p $(BUILD)
	windres -I data/windows -DVER_MAJOR=$(word 1,$(subst ., ,$(VERSION))) \
		-DVER_MINOR=$(word 2,$(subst ., ,$(VERSION))) -DVER_PATCH=$(word 3,$(subst ., ,$(VERSION))) -o $@ $<
endif

all: $(BUILD)/pagemoth$(EXE)

$(BUILD)/pagemoth$(EXE): $(OBJ) $(RES)
	$(CC) $(LDFLAGS) $(SAN) $(APP_LDFLAGS) -o $@ $(OBJ) $(RES) $(ALL_LIBS)

$(BUILD)/%.o: src/%.c $(wildcard src/*.h) Makefile VERSION
	@mkdir -p $(BUILD)
	$(CC) $(CPPFLAGS) $(ALL_CFLAGS) -c -o $@ $<

$(BUILD)/gfx.o: assets/Inter-Regular.ttf assets/Inter-SemiBold.ttf data/pagemoth.svg \
	assets/Merriam-Webster-light.png assets/Merriam-Webster-dark.png

$(BUILD)/unit$(EXE): tests/unit.c $(LIB_OBJ)
	$(CC) $(CPPFLAGS) $(ALL_CFLAGS) $(LDFLAGS) $(if $(filter Windows_NT,$(OS)),-static -mconsole) -Isrc -o $@ tests/unit.c $(LIB_OBJ) $(ALL_LIBS)

check: $(BUILD)/unit$(EXE)
	./$(BUILD)/unit$(EXE)

# Drives the real program on a virtual display; see tests/ui/run.sh.
check-ui: $(BUILD)/pagemoth$(EXE)
	tests/ui/run.sh $(BUILD)/pagemoth$(EXE)
	tests/remote.sh $(BUILD)/pagemoth$(EXE)
	tests/tools.sh $(BUILD)/pagemoth$(EXE)

# libFuzzer over everything that parses text we did not write. Needs clang.
FUZZ_SECONDS ?= 60
build/fuzz/parsers: tests/fuzz/parsers.c $(SRC) $(wildcard src/*.h) Makefile VERSION
	@mkdir -p build/fuzz/corpus
	clang $(ALL_CFLAGS) -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=undefined -Isrc \
		-o $@ tests/fuzz/parsers.c $(filter-out src/main.c,$(SRC)) $(ALL_LIBS)

fuzz: build/fuzz/parsers
	ASAN_OPTIONS=detect_leaks=0 ./build/fuzz/parsers -max_total_time=$(FUZZ_SECONDS) -max_len=4096 \
		-artifact_prefix=build/fuzz/ build/fuzz/corpus tests/fuzz/seeds

lint:
	scripts/lint.sh

install: $(BUILD)/pagemoth$(EXE)
	install -Dm755 $(BUILD)/pagemoth$(EXE) $(BINDIR)/pagemoth$(EXE)
	install -Dm644 data/pagemoth.desktop $(DATADIR)/applications/pagemoth.desktop
	install -Dm644 data/pagemoth.svg $(DATADIR)/icons/hicolor/scalable/apps/pagemoth.svg
	install -Dm644 data/pagemoth.1 $(DATADIR)/man/man1/pagemoth.1
	install -Dm644 data/config.example $(DATADIR)/doc/pagemoth/config.example
	install -Dm644 data/pagemoth.fish $(DATADIR)/fish/vendor_completions.d/pagemoth.fish
	install -Dm644 data/pagemoth.bash $(DATADIR)/bash-completion/completions/pagemoth
	install -Dm644 data/_pagemoth $(DATADIR)/zsh/site-functions/_pagemoth

uninstall:
	rm -f $(BINDIR)/pagemoth$(EXE) $(DATADIR)/applications/pagemoth.desktop $(DATADIR)/icons/hicolor/scalable/apps/pagemoth.svg \
		$(DATADIR)/man/man1/pagemoth.1 $(DATADIR)/doc/pagemoth/config.example $(DATADIR)/fish/vendor_completions.d/pagemoth.fish \
		$(DATADIR)/bash-completion/completions/pagemoth $(DATADIR)/zsh/site-functions/_pagemoth

clean:
	rm -rf build

.PHONY: all check check-ui fuzz lint install uninstall clean
