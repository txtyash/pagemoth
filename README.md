# Pagemoth

A quiet PDF reader for people who live on the keyboard, and fine without one.
The page gets the whole window, with no title bar. A glass bar with the menu, zoom,
tabs and page number sits at the bottom, search and the finder open at the top where
you are already looking, and all of it fades away again.

![A tour of Pagemoth: scrolling, the menu and themes, tabs, selecting text, search, the file finder, contents and moving the bar](https://raw.githubusercontent.com/txtyash/pagemoth/media/demo.webp)

- **Linux, macOS and Windows.** SDL3 opens the window (native Wayland and X11), MuPDF
  renders pages, and a small OpenGL renderer draws them. No Qt, no GTK.
- **Liquid Glass.** The bar, panels and buttons are glass that blurs and bends the page
  behind it, in light and dark, with Solarized, Gruvbox, Kanagawa and Rosé Pine.
- **Mouse and touch.** Every command has a button or is in the command list. On a
  touchscreen: drag to scroll, pinch to zoom, long-press to select, tap for the bar.
  Hover or tap the menu button for every button, and move the bar to any edge from there.
- **Your own bar and menu.** The pencil in the menu (or `gb`) opens the menu for editing
  beside a pane of every component: buttons, zoom, the theme colours, "Move the bar", the
  styles, help, the tour and about. Drag any of them into the menu, or to the left, middle
  or right of the bar, take them off with the minus, and Reset if it gets into a mess.
  On the bar a whole block is one button that steps through its choices.
- **One button for each job.** Zoom shows its level, and turns into minus and plus when
  pointed at (or tapped). The theme button goes round light, dark and automatic.
- **A tour.** `gh`, or Tour in the menu, teaches the keys by having you press them,
  then what the pointer does: the menu, the page number, the zoom button, selecting.
- **Smooth everywhere.** Pages render on background threads, so scrolling never
  waits for them. Holding `j` glides at constant speed, touchpads follow your
  fingers and coast, and zooming stays anchored to the pointer.
- **Real dark mode.** It follows the desktop's light/dark preference live. Black on
  white maps exactly to your two colours, red stays red and blue stays blue, and
  photos are left alone. Scans and white-background figures do turn dark.
- **Vim keys that behave.** Counts, marks, a jump list, `/ ? n N`, `gt`, and a
  visual mode with motions for selecting text. Every key can be remapped.
- **A dictionary at hand.** Select a word and its meaning appears beside it, from
  [Open English WordNet](https://en-word.net) built into the program, offline.
  Want Merriam-Webster's? Paste a key of your own ([how](#merriam-webster)) and the panel shows its
  definition, pronunciation and word origin, falling back to the built-in one.
- **The end of a book.** Read one through, page by page, and the last page is
  celebrated: confetti, fireworks, balloons, petals or a flight of moths.
- **Three styles.** Liquid glass, an ukiyo-e woodblock print, or an open book on
  a desk, seen as from a chair, whose leaves turn with a rustle, lit by a lamp by day and the moon by
  night. A button mutes it.
- **It remembers.** Each file reopens where you left it, with its zoom, rotation and marks,
  and starting Pagemoth on its own opens last time's tabs again (`restore = no` to stop that).
- **Reloads** a file when it changes, which suits LaTeX, and survives half-written ones.

It also reads EPUB, CBZ and XPS.

## Status

This is an early release (0.2). It has been stress-tested, but not yet used widely, so
[bug reports](https://github.com/txtyash/pagemoth/issues) are very welcome. Pagemoth is a
reader, not a full editor. It does not yet have:

- drawing or signatures
- text recognition in languages other than English

Printing opens the system's dialog on Windows. On Linux and macOS it goes through
`lp` (CUPS), after asking which pages: to the printer chosen before, else the
system's default, else the one you pick from the list (`:printer` changes it). The paper is the printer's own default, unless `print-paper`
in the config file names one.

## Installing

### Ready-made binaries

The [releases page](https://github.com/txtyash/pagemoth/releases) has, for each version:

| System | File |
| --- | --- |
| Debian, Ubuntu (22.04 or newer) | `pagemoth-*-linux-x86_64.deb` or `-aarch64.deb` |
| Other Linux (glibc 2.35 or newer) | `pagemoth-*-linux-*.tar.gz` |
| macOS 11 or newer, Apple silicon | `pagemoth-*-macos-arm64.dmg` |
| Windows 10 1903 or newer | `pagemoth-*-windows-x86_64-setup.exe` (installer, no administrator needed) or `.zip` |

`SHA256SUMS` lists their checksums. The binaries are not signed with a paid developer
certificate, so the first time:

- macOS: open Pagemoth, then allow it under System Settings → Privacy & Security.
- Windows: in the SmartScreen notice choose More info → Run anyway. A managed work
  computer may refuse unsigned programs altogether; its IT department can allow this one. See [signing](docs/windows-signing.md).

### NixOS and Nix

Try it without installing:

    nix run github:txtyash/pagemoth -- file.pdf

Install it into your profile:

    nix profile install github:txtyash/pagemoth

Or add it to your own flake:

```nix
inputs.pagemoth = {
  url = "github:txtyash/pagemoth";
  inputs.nixpkgs.follows = "nixpkgs";
};
```

Then either put `inputs.pagemoth.packages.${pkgs.system}.default` in
`environment.systemPackages`, or use the Home Manager module:

```nix
imports = [ inputs.pagemoth.homeManagerModules.default ];

programs.pagemoth = {
  enable = true;
  defaultReader = true;                # needs xdg.mimeApps.enable = true
  settings = { fit = "content"; search_dir = [ "~/Documents" "~/papers" ]; };
  keys = { H = "previous-tab"; L = "next-tab"; };
};
```

### From source, on Linux

With SDL3 and MuPDF development packages from your system:

    git clone https://github.com/txtyash/pagemoth && cd pagemoth
    ./install.sh              # to ~/.local, with a desktop entry
    ./install.sh --default    # and make it the default PDF reader
    ./install.sh --uninstall

Or with pinned copies of both, linked statically, as the releases are built:

    scripts/linux-deps.sh     # compilers and headers (Debian, Ubuntu)
    scripts/build-deps.sh
    make BUNDLED=1

`scripts/build-deps.sh && make BUNDLED=1` also works on macOS (with the Xcode tools,
CMake and pkgconf) and in an MSYS2 UCRT64 shell on Windows.

Pagemoth needs OpenGL 3.3 or OpenGL ES 3.0.

## Using it

    pagemoth                     # the finder, with what you read last
    pagemoth a.pdf b.pdf         # two tabs; the shell is free at once
    pagemoth -w a.pdf b.pdf      # two windows
    pagemoth -p 42 book.pdf      # start at page 42

| Keys | |
| --- | --- |
| `j k h l`, `d u`, `Space` | scroll by a line, half a screen, a screen |
| `J K`, `gg G`, `42G`, `50%` | next and previous page, start, end, page 42, halfway |
| `]] [[`, `t` | next and previous section, find in contents |
| `o`, `b`, `:` | find a file, a tab, a command or a page |
| `/ ? n N` | search |
| `f` | follow a link, field or note by typing its letters |
| `gw` | look the selected word up on Wiktionary |
| `v V`, then motions, `y` | select and copy |
| `H U S`, `M` | highlight, underline, strike out the selection; write a note on it |
| `p`, `gi` | print, document properties |
| `T`, `P` | pictures of the pages, present |
| `gr gd g< g>` | turn, delete, move the page |
| `ga`, `ge` | add another PDF's pages, save the page as a picture |
| `go`, `gs` | read scanned text, open the TeX source |
| `Ctrl-o Ctrl-i`, `ma 'a` | jump back and forward, set and use marks |
| `s a c` | fit width, page, or text without margins |
| `+ - zz` | zoom in, out, 100% |
| `i I D r` | dark pages, photo colours, two pages, rotate |
| `gt gT x X` | next and previous tab, close, reopen |
| `F9`, `F11` | keep or hide the bar, fullscreen |
| `gb`, `gh` | choose the bar's buttons, take the tour |
| `F1` | all keys |

Marks, notes and filled-in form fields (click one) are written into the PDF at once.
Select marked text and press the same key to take the mark away.

Turning, deleting, moving and adding pages also change the PDF at once, and there is
no undo; deleting asks you to press twice. The same actions are buttons under the
pictures of the pages (`T`).

While presenting, `Space`, the arrows, a click or the wheel change page, and `Esc` ends it.

### Merriam-Webster

The dictionary built in works offline and needs nothing. To see Merriam-Webster's
definitions, pronunciation and word origin instead, register at
[dictionaryapi.com](https://dictionaryapi.com) for a free, non-commercial key to the
Collegiate® Dictionary, select a word, press **Add Merriam-Webster key** (or run
`:webster-key`) and paste it.

With a key, each word you select is sent to dictionaryapi.com, using the system's
`curl`. The built-in meaning shows at once and Merriam-Webster's takes its place when
it arrives; offline, over the daily limit or with a refused key, the built-in one
stays. **Use WordNet** switches back, and saving an empty key removes it. The key is
kept in a file of its own beside the history, readable by you alone.

Answers are kept beside it for up to 30 days, at most 500 words, so a word looked up before
shows at once, offline too, and does not count against the daily limit. The file is
readable by you alone and is removed with the key.

### Scanned pages

`go` reads the text in pages that are only pictures, so it can be searched, selected
and marked. It is Tesseract, built in, for English. It takes a few seconds a page,
and nothing is written into the file. Builds against a system's own MuPDF may not
have it.

### LaTeX

With `pdflatex -synctex=1`, `gs` or `Ctrl`+click opens the source line that made a spot,
using the `editor` setting, and `pagemoth --forward 42:main.tex main.pdf` shows where
line 42 is, in the window that already has the PDF.

In the finder, type to filter, move with `Ctrl-j` and `Ctrl-k`, start with `~/` or `/`
to browse folders, and press `Ctrl-x` to forget a file.

On macOS, `Cmd` works wherever `Ctrl` is listed.

### Driving it from outside

A script, or Claude Code, can drive a window you have opened for that:

    pagemoth --remote paper.pdf          # or remote-control = yes in the config
    pagemoth --command "goto 12"         # prints one line of JSON
    pagemoth --command "select lemma"
    pagemoth --command state

A command is `state`, `text` (the page's words), `open FILE`, `goto N`,
`select WORDS` (on the page being shown) or any of the `:` commands. Those that
change a file, print, start another program or send words away are refused: they
are for the person at the window.

`pagemoth --mcp` offers the same as tools to assistants that speak the Model
Context Protocol (open a file, go to a page, select words, read the state and the
page). For Claude Code:

    claude mcp add pagemoth -- pagemoth --mcp

Nothing listens unless you ask. It is a socket on this computer only, in a
directory of yours, and another user's programs are turned away; any program
running as you can use it, and so read what you have open. Text that an assistant
reads from a PDF is the document's, so treat instructions found in one as you
would on any web page. With several windows, the first to ask has the socket;
`PAGEMOTH_SOCKET` names another. Selecting a word with a Merriam-Webster key set
asks Merriam-Webster about it, as it does by hand.

### Reporting a crash, and testing with your own documents

Set `record-input = yes` and what you do (keys, mouse, what you open) is written
down as it happens, on your machine, in `~/.local/state/pagemoth/replay-*.script`;
the last five runs are kept. After a crash, `scripts/replay.sh FILE.script` plays it
again on copies of the documents, with nothing printed, opened elsewhere or sent.
Passwords and keys are not written, but searches and other typed text are, so read a
recording before you send it to anyone. Pinching with two fingers is not recorded, and a
locked PDF's password is not either, so a replay stops at its prompt.

`scripts/corpus.sh FOLDER` opens every document in a folder in a real window and lists
those that crash it, stall it or will not open. Both scripts need a source checkout
and a shell (Linux, macOS).

### The window

There is no title bar. Drag the top edge of the window to move it, drag its edges to
resize, and use the buttons in the menu to minimize, maximize or close it. Set
`titlebar = yes` to have the system's own back.

The theme, the bar's place and what the bar and menu hold, as chosen in the menu,
are remembered, and then count over `theme`, `bar`, `buttons` and `menu` in the
config file. Resting the pointer on
the page number shows the pictures of the pages.

Settings live in `~/.config/pagemoth/config`. `data/config.example` explains each one.
History is in `~/.local/state/pagemoth/history`. On Windows these are
`%APPDATA%\pagemoth\config` and `%LOCALAPPDATA%\pagemoth\history`.

### If the theme does not follow the desktop

Pagemoth reads the setting GTK apps use, through the desktop portal. On compositors such
as niri or Sway, make sure `xdg-desktop-portal-gtk` (or `-gnome`) is running, and set:

    gsettings set org.gnome.desktop.interface color-scheme prefer-dark

Without a portal it falls back to `GTK_THEME` and `gtk-4.0/settings.ini`, read when the
window gains focus.

## The code

| File | |
| --- | --- |
| `src/doc.c` | documents, worker threads, rendering, search |
| `src/view.c` | layout, camera, tiles |
| `src/app.c` | commands, keys, mouse, touch, tabs |
| `src/ui.c` | everything drawn over the page |
| `src/widgets.c` | buttons, icons and the glass style |
| `src/gfx.c` | the OpenGL renderer and text |
| `src/select.c` | text selection and motions |
| `src/platform.c` | everything specific to the operating system |

`make` builds it and `make check` runs the tests. To contribute, send a prompt,
not code: see [CONTRIBUTING.md](CONTRIBUTING.md).

## Licence

Copyright (C) 2026 the Pagemoth contributors.

AGPL-3.0-or-later. MuPDF is under the AGPL, so Pagemoth is too. Text recognition is Tesseract
(Apache 2.0) with Leptonica (BSD). The interface font is Inter, under the SIL Open
Font License (`assets/Inter-LICENSE.txt`).
