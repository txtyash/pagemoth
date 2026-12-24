# Contributing

Bug reports, ideas and patches are all welcome.

## Reporting a bug

Please include:

- what you did, what happened and what you expected
- the output of `pagemoth --version`
- your distribution, compositor or desktop, and graphics driver
- the PDF, if you can share it publicly. Many bugs only show up in one file.

`pagemoth --foreground file.pdf` keeps it attached to the terminal, which helps with crashes.

## Working on the code

    nix develop     # or install SDL3, MuPDF, make and a C compiler yourself
    make
    make check
    ./build/pagemoth --foreground file.pdf

A few things that keep the code simple:

- It is C11 with GNU extensions, tabs for indentation, and no warnings with `-Wall -Wextra`.
- Only worker threads touch a `fz_document`. The main thread asks for work with
  `work_want` and receives messages. The comment at the top of `src/doc.c` explains it.
- Commands and default keys live in two tables in `src/app.c`. The help screen is built
  from them. Update `data/pagemoth.1` when you change them.
- Anything specific to an operating system belongs in `src/platform.c`.
- New interface elements should fade away when they are not needed. The page comes first.

For larger changes, open an issue first so nobody's time is wasted.

Contributions are accepted under the project's licence, AGPL-3.0-or-later.
