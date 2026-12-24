# Pagemoth

A quiet PDF reader for people who live on the keyboard. The page gets the whole
window. Tabs, page numbers, search and the finder appear when they have
something to say and fade away again.

![Pagemoth showing a light page, a dark page with its photo left alone, and the file finder](docs/screenshot.png)

- **No Qt, no GTK.** SDL3 opens the window (native Wayland and X11), MuPDF renders
  pages, and a small OpenGL renderer draws them.
- **Smooth everywhere.** Pages render on background threads, so scrolling never
  waits for them. Holding `j` glides at constant speed, touchpads follow your
  fingers and coast, and zooming stays anchored to the pointer.
- **Real dark mode.** It follows the desktop's light/dark preference live. Black on
  white maps exactly to your two colours, red stays red and blue stays blue, and
  photos are left alone. Scans and white-background figures do turn dark.
- **Vim keys that behave.** Counts, marks, a jump list, `/ ? n N`, `gt`, and a
  visual mode with motions for selecting text. Every key can be remapped.
- **It remembers.** Each file reopens where you left it, with its zoom, rotation and marks.
- **Reloads** a file when it changes, which suits LaTeX, and survives half-written ones.

It also reads EPUB, CBZ and XPS.

## Status

This is an early release (0.1). It has been stress-tested, but not yet used widely, so
[bug reports](https://github.com/txtyash/pagemoth/issues) are very welcome. Pagemoth is a
reader, not an editor. It does not yet have:

- highlights, notes or form filling
- printing
- SyncTeX

## Installing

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

### Other systems

You need a C compiler, make, pkg-config, SDL3 and MuPDF with their headers.

    git clone https://github.com/txtyash/pagemoth && cd pagemoth
    ./install.sh              # to ~/.local, with a desktop entry
    ./install.sh --default    # and make it the default PDF reader
    ./install.sh --uninstall

Pagemoth needs OpenGL 3.3 or OpenGL ES 3.0. It is developed and tested on Linux. The
code is meant to be portable, but macOS is untested, and Windows would need its own
version of `src/platform.c`.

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
| `f` | follow a link by typing its letters |
| `v V`, then motions, `y` | select and copy |
| `Ctrl-o Ctrl-i`, `ma 'a` | jump back and forward, set and use marks |
| `s a c` | fit width, page, or text without margins |
| `+ - zz` | zoom in, out, 100% |
| `i I D r` | dark pages, photo colours, two pages, rotate |
| `gt gT x X` | next and previous tab, close, reopen |
| `F1` | all keys |

In the finder, type to filter, move with `Ctrl-j` and `Ctrl-k`, start with `~/` or `/`
to browse folders, and press `Ctrl-x` to forget a file.

Settings live in `~/.config/pagemoth/config`. `data/config.example` explains each one.
History is in `~/.local/state/pagemoth/history`.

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
| `src/app.c` | commands, keys, mouse, tabs |
| `src/ui.c` | everything drawn over the page |
| `src/gfx.c` | the OpenGL renderer and text |
| `src/select.c` | text selection and motions |
| `src/platform.c` | everything specific to the operating system |

`make` builds it and `make check` runs the tests. See [CONTRIBUTING.md](CONTRIBUTING.md).

## Licence

Copyright (C) 2026 the Pagemoth contributors.

AGPL-3.0-or-later. MuPDF is under the AGPL, so Pagemoth is too. The interface font is Inter, under the SIL Open
Font License (`assets/Inter-LICENSE.txt`).
