# Release Note - satria v1.1.0

satria v1.1.0 brings hybrid workspace support: C and C++ projects can live
and build together in one workspace, and a project's language can be declared
explicitly instead of relying only on source extension detection. The release
also makes library-only workspace projects first-class, so a C++ library with
no binary can cleanly feed a C application in the same workspace.

## Hybrid workspace — C and C++ in one workspace

One `WsBuildfile` can now mix pure-C and C++ member projects. The default,
`use workspace` or explicit `use workspace hybrid`, detects each project's
language from its own sources: a project containing only `.c` files uses the
C toolchain (`gnu11`, `gcc`/`clang`), while a project with `.cpp` files uses
the C++ toolchain (`c++17`, `g++`/`clang++`, C++ linker).

```text
use workspace hybrid       # default: detect each project separately
# use workspace c          # force C for every project
# use workspace cpp        # force C++ for every project

base.lang = c              # per-project override
core.lang = cpp            # cpp and c++ are aliases
```

- `use workspace c` stops the source walk from collecting `.cpp` files, so
  unrelated C++ files in a pure-C project are not compiled or added to the
  compilation database.
- `use workspace cpp` / `c++` forces C++ defaults (`std = c++17`,
  `g++`/`clang++`, C++ linker) even when the project has no `.cpp` source
  yet.
- `<project>.lang` overrides the workspace default for one project; accepted
  values are `c`, `cpp` (alias `c++`), and `hybrid`.
- Unknown language values on `use workspace` or `<project>.lang` are reported
  with a warning and fall back to the workspace default instead of being
  ignored silently.
- The effective language is part of the configuration hash and fast-state
  label (`WsBuildfile:<project>:<lang>`), so switching a project between C and
  C++ invalidates old cached state and recompiles with the new standard and
  driver.

Single-project builds keep the same declarations (`use project c|cpp|c++`),
and plain `use project` continues to auto-detect from the project tree.

## Library-only workspace projects

Workspace projects with `output.binary = false` that declare a library
(`output.libraryName`, static or shared) are now handled as real library
projects instead of being treated as archive-only:

- Their sources are configured and compiled normally, producing objects and
  `lib<name>.a` / `lib<name>.so` artifacts in the workspace root.
- They appear in `compile_commands.json`, including incremental CompDB
  updates.
- The workspace cache and no-op gate cover them, so repeated builds stay a
  true no-op and edits rebuild only the affected work.
- Default `release.files` omits `bin/` entries for binary-disabled projects
  while keeping their requested `lib/lib<name>.a` / `.so` artifacts.
- Archive-only projects (`output.binary = false` with `archive.*` and no
  library request) keep their existing archive-only path and are still
  skipped by the binary phase.

This supports patterns such as a C++ library consumed by a C executable via
`<project>.cdeps` in a hybrid workspace, without a dummy `main` binary.

## Fixes

- Workspace binary-phase worklists now skip every `output.binary = false`
  project consistently, while library-only projects remain in the
  library/compile phase.
- C++ workspace projects that declare their own `headers` no longer inherit
  the workspace-root `include/` as an implicit `-I`, avoiding shadowing of
  standard C++ headers (for example a workspace `include/debug` directory).
- `satria -g compdb` and workspace CompDB generation no longer drop
  library-only projects (`output.binary = false` with a library request).
- Default workspace release contents no longer include a `bin/<name>` entry
  for projects that disable the binary, and library defaults include only the
  requested static/shared variants.
