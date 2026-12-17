# Release Note - satria v1.0.0

v1.0.0 is the first stable release. It ships the native test infrastructure and
Windows support: the `.test` runner introduced earlier now runs the whole suite
on Windows/MSVC as well as POSIX, and both CI workflows call `satria test`
directly instead of the bash harness. It also brings `release.*` to
single-project builds and fixes a set of reporting and dependency issues found
after v0.6.8.

## Added

- `satria backup` / `satria restore`: arsip `tar.gz` seluruh proyek dengan file
  `.sha256` di sampingnya. Backup melewati output build (`bin/`, `build/`,
  `lib/`, `modules/`, `.satria/`, cache) dan `restore` mengekstrak ke staging
  sementara, menolak entri absolut/`..`/non-reguler, serta menolak menimpa file
  yang berbeda tanpa `--force`; cache build dibuang setelah restore.
- `satria clean --skip <list>`: lewati bagian tertentu saat membersihkan
  (`build`, `bin`, `lib`, `modules`, `compdb`, `satria`). Daftar yang sama juga
  berlaku pada clean workspace.
- Fixture `tests/mini_windows`: proyek kecil khusus Windows/MSVC yang dipakai
  CI untuk membangun sekaligus menjalankan executable hasil build di
  `windows-latest`, bukan hanya mengompilasi.

## Unit test runner on both platforms

`satria test <target>` parses and executes `tests/unit/common/*.test` directly
from C (`src/test/parser.c`, `exec.c`, `eval.c`). The bash harness is no longer
the default path; `scripts/lib/parser.sh` and `tests/unit/lib/dsl.sh` remain as
a parity reference, verified by `tests/unit/parser/parity.sh`.

```bash
satria test miniws                 # semua tes target
satria test miniws -s cache_noop   # seleksi nama (boleh daftar dipisah koma)
satria test miniws -j4 -o unit.log # batas job + log
satria test miniws -b              # foreground dipindah ke latar
satria test -w miniws --verbose    # pantau run: entri, ringkasan, detail gagal
satria test miniws --keep          # pertahankan work dir untuk diagnosis
```

The DSL keeps the same shape as the old scripts: a header (`@suite`,
`@fixture`, `@purpose`, `@requires`, `@keep`), actions (`run.build`,
`run.exec`, `run.bg`, `file.*`, `env.*`, `time.*`, `work.*`), assertions inside
`@response`, and `@if`/`@while`/`@for` for control flow. Selectors such as
`project(p).source`, `repo(rel)`, and `work(rel)` resolve against the test work
directory, and `source`/`sources` take the source column of `sources.tsv`
rather than the source+object pair.

`@requires` accepts several space- or comma-separated requirements: `cold` or
`snap` for the run class, and `posix` or `windows` for the platform. A class
mismatch rejects the test; an unmet platform yields `PRECONDITION` (exit 3,
counted as `PRE`) instead of a false FAIL. Tests that depend on `LD_PRELOAD`,
`proc.signal stop/cont`, `#warning + sed -i`, or POSIX shell extraction now
declare `@requires ... posix` explicitly, so the Windows run reports them as
skipped rather than failed. `run.gen tracer-src` generates `tracer_src.h`
without spawning a shell, and `--keep` / `--verbose` retain work directories
and print per-test detail for debugging.

## Windows/MSVC

The suite runs end to end on `windows-latest` through
`.github/workflows/unit-test.yml`:

```bash
gh workflow run unit-test.yml -F suite=miniws -F scenario="" -F jobs=2
```

Latest run: `PASS=506 FAIL=0 PRE=5` (the five PRE are the POSIX-gated tests).
Portability work behind it:

- POSIX-only APIs replaced with portable wrappers (notably the tracer source
  generator, `strtok_r`, and the clock used by report timestamps).
- Data files are written in binary mode: background startup records, cache
  blobs, `report.blob`, and `sources.tsv`. Text-mode writes injected `\r\n` and
  broke `out.matches "...$"` comparisons and byte-for-byte checks.
- `run.exec`/`run.execbg` resolve path-shaped programs to absolute paths and
  fall back to the `.exe` suffix; bare command names stay on `PATH`.
- `glob()` is implemented for MSVC (internal `*`/`?` matcher over one
  directory level), since there is no POSIX `glob(3)`.
- Absolute Windows paths (`D:/...`, `\\...`) are no longer re-prefixed with the
  test work directory, which previously broke `repo()`/`work()` comparisons.
- Watcher liveness is the lock file, not `kill -0`. A killed watcher
  (`TerminateProcess`) cannot run cleanup, so the next watcher reaps stale
  locks; the test verifies that path instead of instant removal.

## Single-project release

`release.*` now works in a plain `Buildfile`, not only in a workspace
`WsBuildfile`. The keys are the same as `pack.*` (`name`, `version`, `output`,
`format`, `compress`, `optimize`, `checksum`, `deb.*`), so a single-project
build can produce `dist/<name>-v<version>.tar.gz` from its build output plus
additional files. Workspace release stays a single package for the whole
workspace, and `--dev` still skips the release phase without touching cache
state. A `release_single` regression test covers the new mode.

## Fixes

- `DEPS_MAX_NODES` removed; the dependency graph now grows dynamically.
  Large translation units no longer hit a fixed edge limit.
- A cold build no longer prints a fake `.satria-version changed` note, and
  the report counts archives as created/up-to-date correctly.
- Duplicate `> Compiling` header and duplicate `Linking` lines removed from
  progress output.
- The ninja generator used only by the 10k-source benchmark is fixed; it no
  longer affects smaller fixtures.
- The single-project edit + relink path is optimised so a one-source change
  stops paying for unrelated planning.

## Stability

v1.0.0 closes the checklist in `todos/stabilitas.md`: the v0.6.8 results are
preserved and every change since then has been covered by a full unit run on
Linux and Windows. The audit for this release found no open correctness issue:
clean build with 0 warnings, `PASS=622 FAIL=0 PRE=0` on both the `miniws` and
`complexws` fixtures, the Windows/MSVC workflow green, and the main flows
(single project, workspace, release, compdb) clean under UndefinedBehaviorSanitizer.

## Known limitations

- `tup` participates in the single-project bench but is still rejected by the
  CI workflow input until verified there.
- The workspace benchmark numbers for this release are attached to the tag;
  local smoke runs are for diagnosis only.
- `.satria-version` belongs to satria's own repository root. Fixture projects
  do not own one, so version-change reporting is tested by building satria
  itself, not by workspace fixtures.
