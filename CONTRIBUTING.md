# Contributing

Bug reports, ideas and patches are all welcome.

## Reporting a bug

Please include:

- what you did, what happened and what you expected
- the output of `pagemoth --version`
- your system (on Linux: distribution, compositor or desktop) and graphics driver
- the PDF, if you can share it publicly. Many bugs only show up in one file.

`pagemoth --foreground file.pdf` keeps it attached to the terminal, which helps with crashes.

## Working on the code

    nix develop     # or: scripts/linux-deps.sh && scripts/build-deps.sh
    make            # without Nix or system libraries: make BUNDLED=1
    make check      # unit tests
    make check-ui   # drives the program on a virtual display, see tests/ui
    ./build/pagemoth --foreground file.pdf

`scripts/verify.sh` runs everything CI runs on Linux. Please run it before opening a
pull request. `CLAUDE.md` holds the project rules, for people and coding agents alike.

A few things that keep the code simple:

- It is C11 with GNU extensions, tabs for indentation, and no warnings with `-Wall -Wextra`.
- Only worker threads touch a `fz_document`. The main thread asks for work with
  `work_want` and receives messages. The comment at the top of `src/doc.c` explains it.
- Commands and default keys live in two tables in `src/app.c`. The help screen is built
  from them. Update `data/pagemoth.1` when you change them.
- Anything specific to an operating system belongs in `src/platform.c`.
- New buttons go in the bar or its menu and what has to be read opens at the top; all use the glass style in `src/widgets.c`, and fade
  away when they are not needed. The page comes first.
- Everything works from the keyboard, and also with a mouse or a finger.

For larger changes, open an issue first so nobody's time is wasted.

Contributions are accepted under the project's licence, AGPL-3.0-or-later.
