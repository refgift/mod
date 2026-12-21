# AGENTS.md — working in `mod`

Zero-dependency **C++23** terminal text editor. Strict Smalltalk-80 **MVC**, pure ANSI/xterm (no ncurses), **Principle of Local Certainty**.

## Principle of Local Certainty (C++ in this repo)

**Definition:** At every point in the program, the next state of a value, resource, or layer is determined by what you can see *here* — types, ownership, and returns — not by distant globals, hidden aliasing, thrown control flow, or a library’s opaque side effects.

This is the C++ discipline `mod` is written under. Prefer it over cleverness, frameworks, and “fix it in the debugger later.”

### 1. Values you can hold

- Prefer **value types** and **move** over shared mutable ownership. `Document`, `CellGrid`, `Event`, `EditOp`, `Config` are data you pass and own.
- **Borrow without stealing:** `std::string_view` / `std::span` for read-only views; the callee must not outlive the owner. No storing views in long-lived members unless the lifetime is obvious and local.
- **No raw `new` / `delete`.** Containers and RAII own memory. Heap is an implementation detail of `std::vector` / `std::string`, not application policy.

### 2. Resources that cannot leak

- POSIX handles live in **RAII guards** (`RawTerminal`, `UniqueFd`, `TempFileGuard`). Constructors acquire; destructors release; move transfers; copy is deleted or meaningless.
- **Failure is data:** fallible I/O and init return `std::expected<T, E>` (or `bool`/`optional` where enough). Callers branch on the value. **Do not** use exceptions for ordinary file/terminal failure (tests may throw only as assertion failures).
- Side effects that must not partially commit (saves, recovery) use **atomic patterns**: temp file → `fsync` → `rename`, secure dirs `0700`, explicit cleanup on success paths.

### 3. Effects you can name

- **Pure cores, impure edges.** `AnsiDecoder` / `AnsiEncoder` / `view::render` have no TTY, no filesystem, no clocks. `RawTerminal` and `Document::{_*` / `safety::*` are the edges. If a function needs the world, its name and type should say so.
- **MVC boundaries are contracts:** Model mutates text+undo; View only reads `const Document&` + `ViewState` into a `CellGrid`; Controller alone sequences events. Do not reach “up” or “sideways” for convenience.
- **One writer for a resource.** The event loop in `main` owns the terminal write path; the editor returns `StepResult` (e.g. OSC 52 payload) instead of writing the TTY itself.

### 4. Types that refuse ambiguity

- Mark results `[[nodiscard]]` when ignoring them is a bug. Use `noexcept` on observers and moves that truly cannot fail.
- Prefer **sum types** for alternatives: `std::variant` events/actions, `std::optional` absence, `std::expected` success/error — over sentinel `-1` / empty string / out-params.
- **Explicit source lists** in the Makefile mirror explicit dependencies: nothing is linked “by accident.”

### 5. Proof over folklore

- Behavior that must stay true gets a **test** (`MOD_TEST`) or a **seed-reproducible fuzzer** (`MOD_FUZZ`). Prefer differential oracles (gap buffer vs `std::string`) over hand-wavy checks.
- Standards first (ECMA-48), then documented private extensions (xterm/Kitty), then **labeled** compatibility shims (Haiku). Do not silently invent protocols.
- After non-trivial edits: `gmake test`; memory-sensitive paths also `gmake sanitize` / targeted `gmake fuzz`.

### What this rejects

| Avoid | Prefer |
|--------|--------|
| Raw owning pointers, dual ownership | Values, `unique` RAII, containers |
| Exceptions for expected I/O failure | `std::expected` / explicit status |
| God objects / callbacks into the TTY from deep helpers | Pure functions + thin edge |
| Hidden global editor/terminal state | Parameters and return values |
| Third-party TUI stacks | Direct ECMA-48 + small private modes |
| “We’ll fix the lifetime later” | Borrow rules visible at the call site |

**In one line:** write C++ so a reader can be *certain* what a function owns, what it may fail as, and what it cannot touch — locally, without a tour of the whole program.

## Commands

Requires **GNU Make** and a C++23 compiler (GCC 14+ or Clang 18+). On FreeBSD/BSD, system `make` is **not** GNU Make: use `gmake` (BSD `make` misparses `patsubst` and links with zero inputs).

```bash
gmake                 # or `make` on Linux — build ./mod
gmake test            # build + run ./mod_test (headless unit tests)
gmake sanitize        # ASan+UBSan unit tests → build/mod_test_san
gmake fuzz            # randomized property fuzzer → build/mod_fuzz
gmake fuzz-san        # fuzzer under ASan+UBSan
gmake clean
gmake install         # PREFIX default /usr/local
gmake doc             # install mod.1 man page
```

Fuzz flags (pass via `FUZZ_ARGS`):

```bash
gmake fuzz FUZZ_ARGS='--list'
gmake fuzz FUZZ_ARGS='--seed 0xdeadbeef --iters 500 --target editor'
gmake fuzz FUZZ_ARGS='--target gap_buffer --seconds 5 --verbose'
```

Defaults: 200 iters/target, 250 steps for stateful targets. Seeds are decimal or `0x` hex; failures print the seed for replay.

Run the binary: `./mod [--color|--no-color] [--wrap|--no-wrap] [--config FILE] [file[:line[:col]]] [+line]`

Man page without install: `man -l mod.1`

There is **no** formatter/linter config, **no** `compile_commands.json`, and **no** CI config in-tree. Clangd without `-Isrc` will report false `file not found` on includes like `view/cell_grid.hpp`.

## Layout

```
src/
  main.cpp              CLI + render/event loop only
  version.hpp           kProgramName / kVersion
  model/                Document, GapBuffer, UndoLog, safety I/O
  view/                 CellGrid, pure render, nesting colorization
  controller/           Editor + keymap/prompt/search + editor_* units
  terminal/             RawTerminal RAII, AnsiDecoder/Encoder, Event types
  config/               mod.conf parse/load/defaults + palette
  util/                 utf8, base64, clipboard helpers
tests/
  test_*.cpp            unit tests (custom framework)
  fuzz/                 seed-reproducible property fuzzers
Makefile                explicit source lists (not wildcards)
mod.1                   man page
```

All production code lives under `namespace mod` (helpers: `mod::utf8`, `mod::base64`, `mod::clipboard`, `mod::safety`, `mod::test`, `mod::fuzz`). Headers use `#pragma once`. Includes are **from `src/`** via `-Isrc`: `"controller/editor.hpp"`, not relative `../`.

## Architecture (control / data flow)

```
TTY bytes → AnsiDecoder → Event (Key|Paste|Resize|Tick)
  → Editor::handle_event → keymap → Symbol | Macro | TokenOp
  → mutates Document + UndoLog
  → Editor::render → view::render(Document, ViewState) → CellGrid
  → AnsiEncoder::diff(prev, next, palette) → single TTY write
```

- **Model** (`Document`): vector of per-line `GapBuffer`. Load/save via `std::expected<..., IoError>`. Refuses non-regular files, NUL binary, size/memory limits. Atomic save: sibling temp + `fchmod` + `fsync` + `rename` (follows symlinks).
- **View**: pure functions over `const Document&` + `ViewState`. No mutation. `CellGrid` is mark/show/hide; wide glyphs use `width` 2 + continuation cell `width` 0.
- **Controller** (`Editor`): owns doc, undo, viewport, prompt, nesting cache, clipboard/status. `main.cpp` owns the terminal and only calls `handle_event` / `render` / OSC 52 write / recovery on hangup.

### Editor translation-unit split

| File | Responsibility |
|------|----------------|
| `editor.hpp` / `editor.cpp` | Public API, ctor/`open_file`, `apply_*`, `handle_event`, `render` |
| `editor_ops.hpp` | `struct EditorOps` — **friend** of `Editor`; static helpers only |
| `editor_edit.cpp` | insert/delete/undo/redo/clipboard/paste |
| `editor_motion.cpp` | cursor motion, word moves, preferred visual column |
| `editor_text.cpp` | indent, comments, search, replace-all |
| `editor_io.cpp` | save, autosave, recovery restore, undo group_seq sync |
| `actions.hpp` | `Symbol` / `Macro` / `TokenKind` / `TokenOp` / `StepResult` |
| `keymap.cpp` | `map_key_event` → `KeyAction` variant |
| `prompt.cpp` / `search.cpp` | prompt buffer + regex search/replace |

When adding editor behavior: put implementation on `EditorOps` in the matching `editor_*.cpp`, call it from `editor.cpp` dispatch. Do not grow unrelated logic into `editor.cpp`.

Action tiers (Smalltalk/led style):

- **Symbol** — atomic primitives (insert char, move, undo, save, toggles…)
- **Macro** — composed edits (indent, cut, paste, comment, delete-word)
- **Token** — modal prompt ops (`Begin`/`Char`/`Erase`/`Done`/`Cancel` for search/goto/replace)

## Non-obvious conventions

### Positions are byte offsets

`Position::{line, col}` — `col` is a **UTF-8 byte index** within the line, not a codepoint or display column. Display/visual columns go through `util/utf8` and viewport `preferred_vcol` (sticky column on vertical motion; reset to `-1` after horizontal edits).

### Undo grouping

`EditOp::group_id` batches multi-step edits (replace-all, cut, indent selection) into one undo/redo step. Use `EditorOps::next_gid` and pass the same `gid` through related `record_*` calls. After loading persistent undo, call `EditorOps::sync_group_seq` so new IDs stay above restored ones.

### Nesting cache

`NestingCache` is incremental: after any doc mutation affecting line L, call `nesting_cache_.invalidate_from(L)` (or earlier). Depth is **per delimiter kind** (`()` / `{}` / `[]`) independently. Profiles: `CLike`, `Lisp`, `Hash`, `Generic` via `detect_profile(path)`.

### Safety / recovery paths

- Crash recovery beside file: `.<name>.mod.recovery` (`mod::safety::recovery_path_for`)
- Persistent undo: `$TMPDIR/mod-<uid>/` or `/tmp/mod-<uid>/` mode `0700`, keyed by content fingerprint
- `main` writes recovery when `next_event` returns empty (SIGTERM/SIGHUP/TTY close); clean quit calls `cleanup_recovery`

### Config

Default path: `$XDG_CONFIG_HOME/mod/mod.conf` or `~/.config/mod/mod.conf`. First run writes defaults **only if missing**. CLI `--color` / `--no-color` / `--wrap` override after load. `TriState` Auto for line numbers/colorize uses path-based defaults (`default_colorize_for_path`).

### Makefile source lists

`CORE_SRCS`, `TEST_SRCS`, and `FUZZ_SRCS` are **explicit**. Adding a `.cpp` under `src/` or `tests/` does nothing until it is listed. Objects land in `build/obj/` (normal) or `build/san/` (sanitizers). Outputs: `./mod`, `./mod_test`, `build/mod_fuzz`, `build/mod_test_san`, `build/mod_fuzz_san`.

## Testing

Custom header-only framework — no GoogleTest/Catch.

```cpp
#include "test_framework.hpp"
MOD_TEST(SuiteName, case_name) {
    EXPECT_TRUE(...);
    EXPECT_EQ(actual, expected);
}
```

Registration is static via `Registrar`; `tests/test_main.cpp` walks `mod::test::registry()`. Suites today: Model, Ansi, Config, Safety, Mvc.

Fuzz targets use `MOD_FUZZ(name, "description")` + `FUZZ_CHECK` / `FUZZ_CHECK_EQ` in `tests/fuzz/`. Registered names include: `gap_buffer`, `document`, `utf8`, `ansi_decoder`, `cell_grid_encoder`, `nesting`, `search`, `config`, `undo_safety`, `editor`. Prefer differential oracles and seed-reproducible `mod::fuzz::Rng` over ad-hoc `rand`.

Headless pattern for editor tests: construct `Editor` with in-memory `Document`, feed `Event`s (`KeyEvent` / `PasteEvent` / …), assert via `document()`, `cursor()`, `render()`, `status_message()`, etc. No TTY required.

After non-trivial changes: `gmake test` at minimum; touch memory/UB-sensitive paths with `gmake sanitize` and relevant `gmake fuzz FUZZ_ARGS='--target …'`.

## Style / design constraints

- C++23 (`std::expected`, `std::span`/`string_view` borrows, `<=>` where used)
- Compile flags: `-std=c++23 -Isrc -Wall -Wextra -Wpedantic -Wconversion -Wno-sign-conversion -O2`
- Prefer `[[nodiscard]]`, `noexcept` on pure observers, value returns over out-params for small types
- Fallible file/terminal init → `std::expected`, not exceptions (tests may throw `mod::test::Failure`)
- Keep layers pure: decoder/encoder/view do not open files or touch the TTY; `RawTerminal` is the only POSIX termios/write boundary
- Do not add dependencies, build systems, or formatters unless explicitly requested

## Known platform notes

- **Terminal I/O**: `AnsiDecoder` follows ECMA-48 CSI (`P* I* F`) and SS2/SS3; modifiers are xterm private (`CSI 1;<mod> F`). Haiku legacy `ESC O <mod>F` is compatibility only. Prefer **Kconsole** on Haiku over stock Terminal. On `__HAIKU__`, BeOS `0x1C`–`0x1F` map to arrows; encoder skips `modifyOtherKeys`. See README “Terminal standards” / “What Fails”.
- Sanitizers need a toolchain that supports `-fsanitize=address,undefined`

## Version

Bump `src/version.hpp` (`kVersion`) when cutting a user-visible release; status bar can show it via `show_version` config.
