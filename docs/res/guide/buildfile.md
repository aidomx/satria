# Satriafile

satria uses a declarative `Satriafile` with `key = value` assignments and `use` declarations.

A representative Satriafile is:

```text
use project

clean as c
library as lib
output as o

root = .
sources = src
headers = include, I., build
flags = Wall, Wextra, O2, MMD, MP
std = gnu11
compiler = cl, gcc, clang

c.build = false
c.compdb = false

o.binaryName = satria
o.binaryDir = bin
o.buildDir = build
o.compileCommands = auto
```

## Minimal form: standard projects

For a standard layout — `src/` for sources, optionally `include/` for
public headers — the whole Satriafile can be a single line:

```text
use project
```

The representative Satriafile above stays valid, but nothing in it is
required: defaults fill only the fields you leave out, and every explicit
declaration wins over the convention. Non-standard layouts therefore stay
free to declare `sources`, `headers`, and output names explicitly.

### Implied defaults

| Field | Default when undeclared |
|---|---|
| `sources` | `src` |
| `headers` | `include` — only when an `include/` folder exists |
| `output.binaryName` | the project folder name (see below) |
| `std` | `gnu11` — or `c++17` when sources contain `.cpp` |
| `output.binaryDir` | `bin` |
| `output.buildDir` | `build` |
| `output.compileCommands` | `auto` |
| `output.libDir` | `lib` |

Notes:

- The binary name is the cwd folder's base name, sanitized: characters
  outside letters, digits, `_`, `-`, `.` become `_` (fallback `satria` if
  the name is unusable).
- `-Iinclude` reaches the compiler and `compile_commands.json` through
  the `headers` convention.
- With the default `sources` but no `.c` files in `src/`, the build fails
  with a guided error: put sources under `src/` or set `sources = ...`
  for a different layout.

## Core fields

### `use project`

Selects project mode. A trailing language selects the source dialect:

```text
use project c
use project cpp
use project c++   /* alias of cpp */
```

Case-insensitive. `use project c` stops the source walk from picking up
`.cpp` files (pure-C project — declare the language instead of relying on
defaults); `use project cpp` (or `c++`) enables C++ defaults (`std`,
compiler, linker) the same way a `.cpp` source would. Plain `use project`
keeps the historical auto-detect behavior. An unknown language token is
reported instead of silently ignored.

### `use workspace`

In a `Satriafile`, `use workspace` selects workspace mode. An optional
trailing language sets the default for every member project:

```text
use workspace hybrid      # default: detect each project from its sources
use workspace c           # force C for every project
use workspace cpp         # force C++ for every project (c++ is an alias)
```

`hybrid` is also the behavior of a bare `use workspace`: a project with
`.cpp` sources uses C++ (`std = c++17`, `g++`/`clang++`), while a pure `.c`
project uses C. Override one project with `<project>.lang = c|cpp|c++|hybrid`.
See the [workspace guide](workspace.md#c-and-c-in-one-workspace) for details.

### `root`

Project root used as the base for project paths.

### `sources`

Source directories scanned for C sources.

### `headers`

Include/header directories. Multiple paths can be comma-separated.

### `flags`

Compiler flags. For example:

```text
flags = Wall, Wextra, O2, MMD, MP
```

`MMD`/`MP` are useful with GNU/Clang dependency files.

### `std`

C language standard, for example:

```text
std = gnu11
```

### `compiler`

Compiler candidates, for example:

```text
compiler = cl, gcc, clang
```

The platform/compiler implementation chooses an available compiler.

## Aliases

The configuration supports aliases:

```text
clean as c
library as lib
output as o
```

Then the corresponding settings can be addressed through the alias:

```text
o.binaryName = app
o.binaryDir = bin
o.buildDir = build
```

## Output

A typical executable configuration:

```text
output as o

o.binaryName = app
o.binaryDir = bin
o.buildDir = build
o.compileCommands = auto
```

Library output can be configured through the output/library fields when the project needs static or shared artifacts.

## Boolean binary switch

`output.binary` is used as a boolean switch in the current configuration model. In particular:

```text
output.binary = false
```

means that the binary artifact is skipped while library/artifact work can still occur.

This distinction is important for workspace projects that exist primarily to
create a library or archive:

- With `output.libraryName` (plus optional `libraryStatic`/`libraryShared`),
  the project is **library-only**: its sources are compiled, recorded in
  `compile_commands.json`, cached/no-op tracked, and released as `lib/`
  artifacts without a binary.
- With `archive.*` and no library request, the project is **archive-only**:
  it is packaged during the archive/library phase and skipped by the binary
  phase.

## Libraries

Platform-specific libraries can be expressed as:

```text
library.default = ssl, crypto
library.linux = m, pthread
library.macos = m
library.windows = ws2_32
```

### Static library archive

`output.libraryName` produces `lib<name>.a` with **one member per compiled
object**, named after the object's basename. When two sources share a
basename (for example `src/install.c` and `src/manager/install.c`), satria
stages the objects with unique names (`install.o` and `manager_install.o`)
before `ar rcs`, so the archive never contains two members with the same
name. If the on-disk archive turns out to be stale (duplicate or obsolete
members from an older build), it is rebuilt from scratch instead of being
patched in place, and the result is `cached` on the next run.

## Platform & compiler suffixes

`flags`, `library`, `headers`, `defines` and `std` accept a target suffix:

```text
<property> = <global value>
<property>.<target> = <specific value>
```

Supported targets — platform: `linux` (includes Android/Termux), `android`,
`macos`, `windows`, `freebsd`, `unix` (POSIX fallback when no platform
suffix matches); compiler: `gcc`, `clang`, `cl`.

The global value is applied first, matching suffix values are appended
after it (duplicates removed). `std` is scalar, so `std.<target>`
overrides the global `std`. Example on Linux with GCC:

```text
flags = Wall, Wextra
flags.linux = D_REENTRANT
flags.gcc = O2
```

resolves to `-Wall -Wextra -D_REENTRANT -O2`.

## Defines

Preprocessor macros are declared without any `-D`/`/D` prefix — satria
translates them for the active compiler (GCC/Clang: `-DDEBUG`, MSVC:
`/DDEBUG`):

```text
defines = DEBUG, VERSION=1.0.0
defines.linux = _POSIX_C_SOURCE=200809L
defines.windows = UNICODE, WIN32_LEAN_AND_MEAN
```

## Process behavior

`foreground` controls process-group/SIGINT behavior. satria can own SIGINT handling and forward interruption to child build processes.

## Background build

`background = true` runs the build in a detached child process. The command
returns to the prompt immediately — exit code 0 means "started
successfully", not "build succeeded" — while the build keeps running with
its stdout/stderr redirected to `.satria/background.log`:

```text
background = true
```

In `Satriafile` it is written as a global line (applies to `satria -w`):

```text
use workspace

background = true
projects = app, tool
```

Monitor the running build with the `watch` command:

```bash
satria               # starts the build in the background
satria watch         # poll progress, then print the build summary and exit
satria watch --full  # stream .satria/background.log live (like tail -f)
satria -w watch      # same for a workspace background build
```

Files written under `.satria/`:

| File | Purpose |
|---|---|
| `build.pid` (`workspace.pid` in workspace mode) | PID of the running build |
| `background.log` | build output; truncated by each new background build |
| `background.status` | `success` or `failed`, written when the build finishes |
| `background.progress` | `pct\|activity` consumed by the watcher |

Rules:

- Runs that are already up-to-date are answered inline by the
  no-op/router path ("Nothing to build") — no child is spawned, so exit
  code 0 means "started" only when a build actually runs in the background.
- A second build is rejected while one is running:
  `Error: Background build is already running (PID: N). Use 'satria watch' to monitor.`
- Ctrl+C inside `watch` only detaches the watcher; the build runs in its own
  session and can be re-attached at any time.
- `clean` is blocked while a background build is running.
- `satria watch` exits 0 on success and 1 on failure.

## Progress

The build UI can be configured with progress settings such as:

```text
progress.bar = true
progress.error = always
```
