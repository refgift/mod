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
- **Data safety**: Refuses non-regular files (directories, FIFOs, devices), NUL-byte binary files, and size/memory limits; saves atomically via sibling temp file + `fchmod` + `fsync` + `rename` while following symlinks.

## Build & Test

Requires a C++23 compiler (GCC 14+ or Clang 18+) and GNU Make.

```bash
make            # build ./mod
make test       # build and run headless ./mod_test
make sanitize   # build and run ./mod_test with ASan + UBSan
make clean
```

## Usage

```bash
./mod [--color | --no-color] [file[:line[:col]]] [+line]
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
| `Ctrl+C` / `Ctrl+X` / `Ctrl+V` | Copy (with OSC 52) / Cut / Lossless paste |
| `Ctrl+/` or `Ctrl+F` | Regex search (`F3` for next match) |
| `Ctrl+G` | Go to `line` or `line:col` |
| `Ctrl+]` | Jump to matching `()` / `{}` / `[]` |
| `F2` | Toggle line numbers |
| `F4` | Toggle nesting colorization on/off |
| `Tab` / `Shift+Tab` | Indent / unindent |
| `Esc` | Cancel prompt or clear selection |

## Roadmap

- **Milestone 1 (current)**: Core MVC + standardized ANSI terminal engine, per-line `GapBuffer`, safe atomic I/O, UTF-8 editing, grouped undo/redo, selection, OSC 52 + lossless bracketed paste, regex search, goto, line numbers, headless unit & sanitizer tests.
- **Milestone 2 (planned)**: Configurable syntax highlighting, configuration files, autosave/recovery, persistent undo.
