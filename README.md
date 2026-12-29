<div align="center">
 <img src="satria_logo.webp" alt="satria logo" width="auto" height="auto">
</div>

# satria
**A simple builder for you.**

`satria` is a simple build tool for C and C++ projects, driven by a declarative `Satriafile`. No Makefile or CMake project is required — define the project once and let satria handle compilation, dependencies, libraries, workspace projects, embedded assets, packaging, and releases.

Cross-platform: Linux, macOS, and Windows (MSVC + MinGW).

Full documentation lives in [satria docs](https://aidomx.github.io/satria/): guides ([getting started](https://aidomx.github.io/satria/guide/getting-started), [Satriafile](https://aidomx.github.io/satria/guide/buildfile), [workspace](https://aidomx.github.io/satria/guide/workspace), [releases](https://aidomx.github.io/satria/guide/releases), [packaging](https://aidomx.github.io/satria/guide/packaging), [profiling](https://aidomx.github.io/satria/guide/profile)) and references ([CLI](https://aidomx.github.io/satria/reference/cli), [Satriafile fields](https://aidomx.github.io/satria/reference/buildfile-fields)).

## Installation

### Linux/macOS
```bash
curl -fsSL https://raw.githubusercontent.com/aidomx/satria/main/install.sh | sh
```
The script installs the prebuilt `satria` binary from the repository.

### Bootstrap from source
```bash
./install.sh --dev
```
Requires a C compiler such as `gcc` or `clang`. The resulting binary is `build/bin/satria`.

### Windows
From a source tree, use MSVC (`cl.exe`) or MinGW (`gcc`) without CMake:
```powershell
.\install.ps1 --dev
```
The resulting binary is `build\bin\satria.exe`.

## Usage
```bash
satria            # build project from Satriafile
satria -f FILE    # use a different Satriafile
satria init       # create a new Satriafile
satria init -w    # create a new Satriafile
satria -w         # build all projects in the workspace
satria -w NAME    # build project NAME and its dependencies
satria -w release -- name=NAME    # release a single project via CLI
satria clean      # clean build artifacts
satria profile archive=DIR [with=tar,gz|tar,xz|tar,bz2]  # measure operations
satria profile library=DIR [with=static|shared|static,shared]
satria profile binary=DIR [jobs=N] [--report FILE]
satria version    # display satria version
satria help       # display help
```
Without arguments, `satria` looks for a `Satriafile`. The mode is declared inside the file: `use project` for a single project, `use workspace` for a multi-project workspace — no `-w` needed. The old names `Buildfile` and `WsBuildfile` (plus `Buildfile.ws` and `Buildfile.workspace`) are still read with a deprecation warning; rename them to `Satriafile`.

## Satriafile
For a standard project — a `src/` folder (and an optional `include/` folder) — a single line is enough; the rest follows satria conventions:
```text
use project
```
Default conventions: `sources = src`, `headers = include` (if the folder exists), binary name = project folder name, `std = gnu11`, output in `bin/` and `build/`. C++ projects need no extra declaration: when sources contain `.cpp`, `std` defaults to `c++17` and the toolchain switches to `g++`/`clang++` automatically. Non-standard projects are still free to declare everything explicitly — explicit fields always override conventions:
```text
use alias
clean as c
output as o
root = .
sources = src
headers = include, I.
flags = Wall, Wextra, O2, MMD, MP
std = gnu11
compiler = gcc, clang
o.binaryName = app
o.binaryDir = bin
o.buildDir = build
o.compileCommands = auto
```
Legacy config names (`Buildfile`, `WsBuildfile`, `Buildfile.ws`, `Buildfile.workspace`) are still read with a deprecation warning. The complete list of fields and defaults is available at [reference/buildfile-fields](https://aidomx.github.io/satria/reference/buildfile-fields).

## Multi-project Workspace
A `Satriafile` that starts with `use workspace` manages multiple projects at once. A minimal workspace just lists the projects — each project follows the standard convention (a `<name>/` folder containing `src/`), without needing its own Satriafile:
```text
use workspace
projects = rupamod, rupa, ruka
```
Projects can mix C and C++ in one workspace: `use workspace` defaults to
hybrid language detection per project, while `use workspace c|cpp` and
`<project>.lang = c|cpp|hybrid` force or override it. A library-only project
(`output.binary = false` with `output.libraryName`) still compiles and can be
consumed from a C or C++ binary via `cdeps`.
Per-project settings, dependencies, and cross-project library references can still be declared for non-standard layouts:
```text
projects.rupamod as mod
projects.rupa as rupa
ruka.depends_on = rupamod
rukalib.linux = rupa
rupalib.linux = ruka
```
Commands:
```bash
satria -w          # build + release all projects
satria -w rupa     # build rupa and its dependencies
satria -w clean    # clean the entire workspace
```
satria builds the workspace in two phases — the library pass creates `lib<name>.a`/`.so` without linking, and the binary pass links the final binaries after all libraries are available — so cross-library dependencies (`rupa <-> ruka`) can still be built. Details in [guide/workspace](https://aidomx.github.io/satria/guide/workspace).

## Release
The workspace separates `projects` (build units) and `release` (distribution units):
```text
release.name = rupa
release.target = deb
```
```bash
satria -w                          # build + release all -> dist/release/
satria -w release -- name=rupa     # release a single project via CLI
```
Releases can be fully triggered from the CLI without declaration in `Satriafile`. Details in [guide/releases](https://aidomx.github.io/satria/guide/releases).

## Other Features
- **Incremental build** — two-layer header tracking (mtime + content hash), dependency/fingerprint cache; see [guide/incremental](https://aidomx.github.io/satria/guide/incremental).
- **Parallel build** — `-j[N]`, defaults to the number of CPU cores.
- **compile_commands.json** — `o.compileCommands = auto` for clangd; see [reference/compdb](https://aidomx.github.io/satria/reference/compdb).
- **Archive** — `archive.*` for archive-packaged projects; see [guide/embedded-and-archives](https://aidomx.github.io/satria/guide/embedded-and-archives).
- **Embedded files** — archives become binary objects and are embedded into binaries/libraries; see [guide/embedded-and-archives](https://aidomx.github.io/satria/guide/embedded-and-archives).
- **Packaging** — `pack.*`: tarball, `.deb` (file mapping, merging across projects, sha256 checksum); see [guide/packaging](https://aidomx.github.io/satria/guide/packaging).
- **Library output** — static + shared from the same objects (`output.libraryName`, `output.libraryShared`).
- **build.ninja conversion** — `satria -xf build.ninja` (temporary) or `-xcf` (kept); see [reference/satria-ninja-import](https://aidomx.github.io/satria/reference/satria-ninja-import).
- **Interrupt (Ctrl+C)** — SIGINT is forwarded to compiler jobs; a canceled build does not record a success snapshot. Details in [reference/errors-and-interrupts](https://aidomx.github.io/satria/reference/errors-and-interrupts).
- **Profiling** — `satria profile` measures archive/library/binary costs without touching build state; see [guide/profile](https://aidomx.github.io/satria/guide/profile).

## License
MIT — see [LICENSE](./LICENSE).
