# Pagemoth

A quiet PDF reader in C: SDL3 (window, input), MuPDF (parsing, rendering, and its
bundled Tesseract for scanned pages), a small
OpenGL 3.3 / ES 3.0 renderer. Linux, macOS, Windows. No other dependencies; do not
add any without being asked.

## Commands

    scripts/linux-deps.sh            # once: system packages (Debian, Ubuntu)
    scripts/build-deps.sh            # once: pinned static MuPDF and SDL3
    make BUNDLED=1 -j4               # build/pagemoth
    make BUNDLED=1 check check-ui    # unit tests, UI scripts on Xvfb
    scripts/verify.sh                # everything CI checks on Linux
    scripts/bench.sh                 # budgets for speed, memory and idle time
    scripts/corpus.sh FOLDER         # open every document there, list crashes and stalls
    scripts/replay.sh FILE.script    # play a record-input recording again
    scripts/check-vulns.sh           # known vulnerabilities in the pinned libraries
    scripts/demo.sh                  # build/demo.webp, the README's video (ffmpeg)

## Where things are

    src/app.c       commands, key bindings, mouse and touch, tabs, main state
    src/ui.c        bar, menu, tabs, search, finder, help, about, message screens
    src/widgets.c   buttons, hit testing, icons, the glass panel style
    src/gfx.c       OpenGL, shaders (including the glass), text
    src/view.c      camera, scrolling, zoom, page layout
    src/doc.c       MuPDF workers, caches, page text
    src/edit.c      marks, notes, form fields, pages, saving the PDF
    src/pages.c     the sheet of page pictures
    src/synctex.c   between a PDF and its TeX source
    src/toolbar.c   which buttons the bar and the menu hold
    src/tutor.c     the steps of the tour
    src/dict.c      the built-in dictionary
    src/cheer.c     the celebration at the end of a book
    src/style.c     the looks beside glass: the print, the book and its turning leaves
    src/remote.c    --command and --mcp: a window driven from outside
    src/record.c    record-input: what is done, written down to be played again
    src/platform.c  the only file with OS-specific code
    src/script.c    --script driver used by tests/ui
    tests/          unit.c, ui/*.script, remote.sh, fuzz/

## Rules

- Run `scripts/verify.sh` before pushing. CI must be green on all systems.
- Never weaken, skip or delete a test to get green.
- A bug fix comes with a test that fails without it: `tests/unit.c` for logic,
  `tests/ui/*.script` for behaviour. New buttons and commands get a UI step.
- After a UI change, look at the screenshots in `build/ui/`, in light and dark.
- Before pushing a non-trivial change, have the `reviewer` agent
  (`.claude/agents/reviewer.md`) read the diff; give it no explanation of yours.
- Keyboard first, but every action also works by mouse and touch.
- All chrome is drawn with `w_glass` / `w_button`: no other panel or button styles.
  `w_glass` is what a style changes, so a panel drawn with it follows the style.
- Keep the reader's eyes at the top: what is looked at for a while (search, finder,
  commands, help, about, messages) opens at the top. Buttons sit in the bar, at the
  bottom unless moved, and inside its menu.
- MuPDF calls that can fail go inside `fz_try`; each thread uses its own context.
- Workers render and read text (`work_want`, then messages). The main thread touches
  `d->fz` only for short operations (permissions, metadata, edits), with `d->lock` held.
- C11 with GNU extensions, tabs, no warnings. Chrome fades when not needed: the page
  comes first.
- Commands and default keys are two tables in `src/app.c`; help is built from them.
- Pointers into `Doc` data do not survive a tab close, reload or eviction: copy.
- A new command, key or setting is added to README.md, data/pagemoth.1,
  data/config.example and the shell completions where they list it.
- Idle means idle: no redraws or wakeups when nothing changes.

## What runs by itself

`ci.yml` on every push; `codeql.yml` on pushes and weekly; `fuzz.yml` nightly, keeping
its corpus; `maintenance.yml` weekly (newer or vulnerable libraries, `bench.sh`);
Dependabot monthly for the actions. A red one is work to do, not noise to silence.

## Releasing

Set VERSION, merge to main, then tag `v<VERSION>` and push the tag (only when the
owner asks). `.github/workflows/release.yml` builds, tests and publishes.

The README's video is filmed by `scripts/demo.sh` from `docs/demo.script`; CI publishes
it on every push to main. A new feature or look gets a step in that script.
