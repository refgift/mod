# `mod`

A minimal, zero-dependency **C++23** terminal text editor built on **standardized ANSI / ECMA-48 + modern xterm protocols** (no `ncurses`), structured around a strict **Smalltalk-80 Model / View / Controller** architecture and the **Principle of Local Certainty**.

## Architecture

```
POSIX TTY (RawTerminal RAII)
  │ raw bytes
  ▼
AnsiDecoder (pure) ──► Event (Key / Paste / Resize)
  │
  ▼
Controller / Editor (Symbol / Macro / Token)
  │ mutations + UndoLog
  ▼
Model (Document + per-line GapBuffer)
  │ const borrow
  ▼
View (pure render -> CellGrid: mark / show / hide)
  │ prev vs next CellGrid
  ▼
AnsiEncoder (pure diff -> synchronized ANSI + OSC 52)
  │ single buffered write
  ▼
POSIX TTY
```

- **Standardized ANSI, zero curses**: Uses alternate screen (`?1049h/l`), synchronized updates (`?2026h/l`), bracketed paste (`?2004h/l`), xterm `modifyOtherKeys` + Kitty CSI-u, and OSC 52 clipboard.
- **Structural nesting colorization (optional, `F4`)**: Colors `()` (expressions / Lisp lists), `{}` (statement blocks), and `[]` (subscripts/vectors) by **independent per-kind nesting depth**, cycling a 6-color ANSI palette with no depth limit (built for deeply nested Lisp as well as C/C++), and highlights mismatched/unmatched closers in red. Skips strings and comments (including Lisp `'`, `;`, `#\(` char literals, and nested `#| ... |#` block comments). Defaults on for code files, off for plain text/Markdown, and toggles live anytime with `F4` or `--color` / `--no-color`.
- **Local Certainty**: Value semantics, `std::expected` for fallible file I/O and terminal initialization, `std::span`/`std::string_view` borrows, RAII POSIX handles (`RawTerminal`, `UniqueFd`, `TempFileGuard`), zero raw `new`/`delete`, and zero external libraries.
- **Paper-like data safety**: Refuses non-regular files (directories, FIFOs, devices), NUL-byte binary files, and size/memory limits; saves atomically via sibling temp file + `fchmod` + `fsync` + `rename` while following symlinks; writes crash-recovery files (`.<name>.mod.recovery`) on periodic autosave and `SIGTERM`/`SIGHUP` (restorable with `F6`); persists undo/redo across sessions in a `0700` per-user directory verified by content fingerprint.

## Terminal standards

Input and output follow **ECMA-48 / ISO 6429** first, then documented private extensions:

| Layer | Sequences |
|---|---|
| ECMA-48 | CSI (`ESC [` / `0x9B`) with `P* I* F` byte classes; SS2/SS3 (`ESC N`/`O`, `0x8E`/`0x8F`); cursor finals CUU/CUD/CUF/CUB (`A`–`D`) |
| DEC VT | Application cursor keys `SS3 A/B/C/D`; private modes via CSI `?` |
| xterm | Modified keys `CSI 1;<mod> A` (not in ECMA-48); `modifyOtherKeys`; OSC 52 |
| Kitty | CSI-u `CSI <cp>;<mod> u` |
| Compat | Haiku legacy `ESC O <mod> A` (non-standard SS3-with-digits) |

Keyboard **modifiers are not part of ECMA-48**; they are private terminal practice. Prefer terminals that emit the xterm CSI form.

## What Fails
- **Haiku Terminal** (prefer **Kconsole** as a workaround — it speaks closer to standard xterm CSI):
  - **Shift+arrows printing `A`/`B`/`C`/`D`:** Haiku 2024–mid-2026 sent modified arrows as non-ECMA `ESC O 2 B` (SS3 + digit). A strict one-byte SS3 parser ate `2` and inserted `B`. `mod` accepts that form for compatibility and also the standard xterm `CSI 1;2 B`.
  - BeOS raw arrow bytes (`0x1C`–`0x1F`) when built with `__HAIKU__`; skip `modifyOtherKeys` setup (Haiku misreads `CSI > 4;2 m` as SGR).
  - Still Terminal-local: Ctrl+Shift+Up/Down and Shift+PgUp/PgDn never reach the PTY; no CSI-u / modifyOtherKeys.

## Build & Test

Requires a C++23 compiler (GCC 14+ or Clang 18+) and GNU Make.

```bash
make            # build ./mod
make test       # build and run headless ./mod_test
make sanitize   # build and run ./mod_test with ASan + UBSan
make fuzz       # build and run randomized property-based fuzzer (build/mod_fuzz)
make fuzz-san   # build and run fuzzer under ASan + UBSan (pass FUZZ_ARGS="--seed ... --iters ...")
make install    # install mod to $(PREFIX)/bin (default /usr/local/bin)
make doc        # install man page mod.1 to $(PREFIX)/share/man/man1
make clean
```

Read the manual page directly with `man -l mod.1` (or `man mod` after `make doc`).

## Usage

```bash
./mod [--color | --no-color] [--wrap | --no-wrap] [--config FILE] [file[:line[:col]]] [+line]
```

### Keybindings

| Key | Action |
|---|---|
| `Ctrl+S` | Save (atomic write) |
| `Ctrl+Q` | Quit (press twice if modified) |
| `Ctrl+Z` / `Ctrl+Y` | Undo / Redo |
| `Ctrl+A` | Select all |
| `Shift+Arrows / Home / End` | Extend selection |
| `Ctrl+Left` / `Ctrl+Right` | Word left / right |
| `Ctrl+Home` / `Ctrl+End` | Top / bottom of document |
| `Ctrl+C` / `Ctrl+X` / `Ctrl+V` | Copy (OSC 52 / external cmd) / Cut / Lossless paste |
| `Ctrl+/` or `Ctrl+F` | Regex search (`F3` for next match) |
| `Ctrl+R` | Regex replace all (one atomic undo step) |
| `Ctrl+G` | Go to `line` or `line:col` |
| `Ctrl+K` | Toggle line comment (`//`, `;` in Lisp, `#` in shell/Python) |
| `Ctrl+W` | Delete previous word |
| `Ctrl+]` | Jump to matching `()` / `{}` / `[]` |
| `F2` | Toggle line numbers |
| `F4` | Toggle nesting colorization on/off |
| `F5` | Toggle soft word wrap on/off |
| `F6` | Restore unsaved buffer from crash recovery file (undoable) |
| `Tab` / `Shift+Tab` | Indent / unindent (respects `spaces_for_tab` & `tab_width`) |
| `Enter` | Smart indent (keeps indent, adds a level after `{`, `(`, `[`) |
| `Esc` | Cancel prompt or clear selection |

## Configuration (`~/.config/mod/mod.conf`)

On first run, `mod` writes a commented default `~/.config/mod/mod.conf` (or `$XDG_CONFIG_HOME/mod/mod.conf`) without overwriting an existing file. Pass `--config FILE` to use a different config file.

```ini
tab_width=4
spaces_for_tab=0
show_line_numbers=0        # 0, 1, or auto
colorize=auto              # 0, 1, or auto
word_wrap=0
show_version=1
persistent_undo=1          # save/restore undo history across sessions
autosave_edits=50          # write recovery file every N edits (0 disables)
autosave_seconds=60        # write recovery file after N idle seconds (0 disables)
system_clipboard=1         # 0 disables outgoing OSC 52
clipboard_copy=            # e.g. wl-copy, xclip -selection clipboard, pbcopy
clipboard_paste=           # e.g. wl-paste --no-newline, xclip -selection clipboard -o, pbpaste

# Nesting delimiter palette (names, LIGHT_* / BRIGHT_*, DEFAULT, or 0-255)
nest1_fg=LIGHT_BLUE
nest2_fg=LIGHT_CYAN
nest3_fg=LIGHT_GREEN
nest4_fg=LIGHT_YELLOW
nest5_fg=LIGHT_MAGENTA
nest6_fg=LIGHT_RED
mismatch_fg=LIGHT_WHITE
mismatch_bg=RED
```

## Roadmap

- **Completed**: Core MVC + standardized ANSI terminal engine, per-line `GapBuffer`, safe atomic I/O, crash-recovery autosave (`SIGTERM`/`SIGHUP` + `F6` restore), persistent undo across sessions, UTF-8 editing, grouped undo/redo, selection, OSC 52 + external clipboard commands + lossless bracketed paste, regex search & replace (`Ctrl+R`), `Ctrl+K` comments, `Ctrl+W`, smart indent, soft word wrap (`F5`), optional structural nesting colorization (`F4`) with independent `{}`/`()`/`[]` depth & `Ctrl+]` jump, `~/.config/mod/mod.conf`, `mod.1` man page, headless + ASan/UBSan tests, and deterministic seed-reproducible randomized fuzz testing harness (`make fuzz` / `make fuzz-san`).
