# AGENTS.md — working in `mod`

Zero-dependency **C++23** terminal text editor. Strict Smalltalk-80 **MVC**, pure ANSI/xterm (no ncurses). Guiding ideas: **Local Certainty** (C++), **Document Primacy** (editing), change order functional → formal → cosmetic → regress.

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
- Optional structural heat: the **quality boil loop** (see below) picks cold headers; heat must still obey change priority (functional → formal → cosmetic).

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

### Change priority (highest first)

When deciding what to do or how far to polish a change:

1. **Functional** — correct behavior for real users and platforms (keys work, save is atomic, selection extends, Haiku/Kconsole paths decode). Broken UX beats elegant code every time.
2. **Formal** — Local Certainty, MVC boundaries, ECMA-48 layering, `std::expected`/RAII, explicit types. Structure that keeps the next change safe.
3. **Cosmetic** — naming nits, comment wordsmithing, drive-by renames, formatting-only diffs. Do only when they do not obscure (1) or (2).
4. **Regress** — last. Avoid churn that reopens settled behavior, “cleanups” that drop platform shims, or refactors without tests. Prefer additive fixes and seed-reproducible coverage over ripping out compatibility.

**Rule of thumb:** ship the functional fix with enough formality to stay certain; cosmetics and broad refactors wait. Never regress a passing platform path for style.

## Principle of Document Primacy (text editing in this repo)

**Definition:** The **document** is the only durable meaning of the user’s text. Everything else — caret, selection, screen, colors, prompts, key bytes — is either a **coordinate into** that document, a **named operation on** it, or a **pure projection of** it. Editing stays understandable when those three stay separate.

This is Local Certainty applied to an editor (and why vi’s modes and plain `hjkl` mattered historically: stable meaning without depending on the terminal’s arrow dialect).

### 1. The buffer is the text

- `Document` (per-line `GapBuffer`) holds the bytes. Load/save/recovery/fingerprint talk to **that**, not to the `CellGrid`.
- There is no second “display string” that edits must keep in sync. If the screen disagrees with the document, the screen is wrong.
- Binary/NUL/non-regular inputs are refused at the model edge so the buffer stays a **text** value.

### 2. Positions are coordinates, not glyphs

- `Position {line, col}` uses **UTF-8 byte offsets** within a line. Motion and edit APIs clamp through `Document::clamp`.
- Display columns, sticky `preferred_vcol`, wide glyphs, and soft wrap live in the **view** path. Do not store screen (x,y) as the source of truth for “where the user is.”
- Selection is an interval: cursor + optional anchor. Extending motion updates the interval; the document is unchanged until a mutating Symbol/Macro runs.

### 3. Interaction is a language of named edits

- Key bytes are decoded to `Event`, then mapped to **Symbol** (atomic), **Macro** (composed), or **Token** (modal prompt) — never applied as raw CSI soup to the buffer.
- Every mutating edit that the user can reverse is recorded on `UndoLog` (`EditOp` + `group_id` for multi-step macros like replace-all or indent). Undo/redo replay the log; they do not “guess” from the screen.
- Prompts (search/goto/replace) are Token sessions: temporary UI state until `Done` commits a named effect (or `Cancel` discards it).

### 4. The screen is a report

- `view::render(doc, ViewState) → CellGrid` is pure. Nesting color, line numbers, status, and wrap are **annotations**, not model fields.
- `AnsiEncoder::diff` only publishes the report. Terminal quirks (Haiku SS3, missing modifiers) are handled in **decode**, so the edit language stays stable even when the wire format is not.
- Prefer portable meaning where it helps (plain characters, named Symbols). Arrow/CSI paths are adapters into that language — the same lesson as vi’s normal mode, without requiring modes unless we add them deliberately.

### 5. Durability is part of editing

- A successful edit is not fully “done” until the user can recover it: atomic save, crash recovery beside the file, optional persistent undo keyed by content fingerprint.
- Autosave and signal paths write recovery without inventing a parallel document type — same `Document`, same bytes.

### What this rejects

| Avoid | Prefer |
|--------|--------|
| Editing by mutating screen cells | Mutate `Document`, re-render |
| Caret as display (row,col) only | Byte `Position` + view projection |
| Ad-hoc string patches with no undo | `EditOp` / grouped undo |
| Key handler that both parses CSI and splices text | Decode → map → `apply_symbol` / Macro |
| Color/syntax as buffer metadata | View/nesting cache over `const Document&` |
| “It looked right in the terminal” as proof | Headless events + document assertions |

**In one line:** the document is the text; keys name reversible operations on positions; the screen only reports the result.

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

### Quality boil loop (find work)

External tool: `quality` ([refgift/quality](https://github.com/refgift/quality)) — software thermometer on headers (`.hpp` / `.h` / …). Higher °F is better; directory average is a progress signal.

```bash
quality . 2>&1 | sort -k2 -n | head -3   # coldest three (work queue)
quality . 2>&1 | head -3                 # directory average °F
```

**Iterate:**

1. Rank cold headers (`sort -k2 -n | head -3`).
2. Heat the coldest with **real** structure (thin headers, shared helpers, fewer duplicate lines, honest comments) — not keyword games.
3. `gmake test` (and targeted `gmake fuzz` when the path is undo/editor/safety).
4. Re-rank; repeat until the floor is warm enough or only vocabulary/size floors remain.

**What the score cares about (entropy → colder):** complexity keywords (`if`/`while`/`return`/… with **identifier boundaries** so `undo`/`noexcept` do not false-hit), duplicated long lines, LOC, low comment ratio (under 8% costs extra). Prefer moving logic and fat macros into `.cpp`; keep headers as contracts.

**Mnemonic:** **h** in `.hpp` is the hot surface (declarations); **c** in `.cpp` is where cold implementation lives — the tool scores headers by design.

**Do not:** rename domain words solely to game the meter, strip platform shims, or skip tests after a “heat” pass. Formal heat is fine; regress is not.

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
  main.cpp              CLI + session loop (step / frame / leave)
  version.hpp           kProgramName / kVersion
  model/                Document, GapBuffer, UndoLog, safety I/O
  view/                 CellGrid, pure render, nesting colorization
  controller/           Editor + keymap/prompt/search + editor_* units
  terminal/             RawTerminal RAII, AnsiDecoder/Encoder, Event types
  config/               mod.conf parse/load/defaults + palette
  util/                 utf8, base64, clipboard helpers
tests/
  test_framework.{hpp,cpp}  unit-test registry + EXPECT_* helpers
  test_*.cpp            unit tests (custom framework)
  fuzz/                 seed-reproducible property fuzzers
Makefile                explicit source lists (not wildcards)
mod.1                   man page
```

All production code lives under `namespace mod` (helpers: `mod::utf8`, `mod::base64`, `mod::clipboard`, `mod::safety`, `mod::test`, `mod::fuzz`). Headers use `#pragma once`. Includes are **from `src/`** via `-Isrc`: `"controller/editor.hpp"`, not relative `../`.

## Architecture (control / data flow)

```
TTY bytes → AnsiDecoder → Event (Key|Paste|Resize|Tick)
  → Editor::step(Event) → keymap → Symbol | Macro | TokenOp
  → mutates Document + UndoLog
  → Editor::frame → view::render(Document, ViewState) → CellGrid
  → AnsiEncoder::diff(prev, next, palette) → single TTY write
```

- **Model** (`Document`): vector of per-line `GapBuffer`. Load/save via `std::expected<..., IoError>`. Refuses non-regular files, NUL binary, size/memory limits. Atomic save: sibling temp + `fchmod` + `fsync` + `rename` (follows symlinks).
- **View**: pure functions over `const Document&` + `ViewState`. No mutation. `CellGrid` is mark/show/hide; wide glyphs use `width` 2 + continuation cell `width` 0.
- **Controller** (`Editor`): owns doc, undo, viewport, prompt, nesting cache, clipboard/status. `main.cpp` owns the terminal and only calls the session trio `step` / `frame` / `leave` (plus OSC 52 write).

### Editor translation-unit split

| File | Responsibility |
|------|----------------|
| `editor.hpp` / `editor.cpp` | Public API, ctor/`open_file`, `apply_*`, session trio `step`/`frame`/`leave` |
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
- `main` calls `leave(false)` when `next_event` returns empty (SIGTERM/SIGHUP/TTY close); clean quit uses `leave(true)`

### Config

Default path: `$XDG_CONFIG_HOME/mod/mod.conf` or `~/.config/mod/mod.conf`. First run writes defaults **only if missing**. CLI `--color` / `--no-color` / `--wrap` override after load. `TriState` Auto for line numbers/colorize uses path-based defaults (`default_colorize_for_path`).

### Makefile source lists

`CORE_SRCS`, `TEST_SRCS`, and `FUZZ_SRCS` are **explicit**. Adding a `.cpp` under `src/` or `tests/` does nothing until it is listed. Objects land in `build/obj/` (normal) or `build/san/` (sanitizers). Outputs: `./mod`, `./mod_test`, `build/mod_fuzz`, `build/mod_test_san`, `build/mod_fuzz_san`.

## Testing

Custom framework (no GoogleTest/Catch): macros in `tests/test_framework.hpp`, helpers in `tests/test_framework.cpp`.

```cpp
#include "test_framework.hpp"
MOD_TEST(SuiteName, case_name) {
    EXPECT_TRUE(...);
    EXPECT_EQ(actual, expected);
}
```

Registration is static via `Registrar`; `tests/test_main.cpp` walks `mod::test::registry()`. Suites today: Model, Ansi, Config, Safety, Mvc.

Fuzz targets use `MOD_FUZZ(name, "description")` + `FUZZ_CHECK` / `FUZZ_CHECK_EQ` in `tests/fuzz/`. Registered names include: `gap_buffer`, `document`, `utf8`, `ansi_decoder`, `cell_grid_encoder`, `nesting`, `search`, `config`, `undo_safety`, `editor`. Prefer differential oracles and seed-reproducible `mod::fuzz::Rng` over ad-hoc `rand`.

Headless pattern for editor tests: construct `Editor` with in-memory `Document`, feed `Event`s via `step` (`KeyEvent` / `PasteEvent` / …), assert via `document()`, `cursor()`, `frame()`, `status_message()`, etc. No TTY required. Setup helpers: `goto_position`, `set_colorize`, `set_word_wrap`; durability edge: `leave(clean_quit)`.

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
