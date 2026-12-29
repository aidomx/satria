# Release Note - satria v1.2.0

satria v1.2.0 makes **`Satriafile`** the default configuration filename for
both single-project and workspace modes. Mode is detected from the first
`use` line inside the file (`use project` or `use workspace`), and the old Ruby
name `Buildfile` together with `WsBuildfile` are deprecated. This release also
raises the workspace project limit and makes cdeps link order safe on GNU/ELF
and macOS.

## `Satriafile` as the default configuration name

`Buildfile` is a Ruby filename, so satria now uses `Satriafile` everywhere:

```text
# single project
use project

# workspace
use workspace
```

- `satria init` and `satria init -w` write `Satriafile`.
- Running plain `satria` detects workspace mode from `use workspace` in
  `Satriafile`; `-w` still works.
- `-f Satriafile` also auto-detects workspace mode.
- `init` refuses to overwrite when a legacy name exists and asks you to rename
  it first.
- The repository configuration at the project root was renamed from
  `Buildfile` to `Satriafile`.

### Legacy names still work during the transition

Old names are still read with a one-time deprecation warning:

- `Buildfile` — single project
- `WsBuildfile`, `Buildfile.ws`, `Buildfile.workspace` — workspace

The warning asks you to rename the file to `Satriafile`. Detection order is
`Satriafile`, `WsBuildfile`, `Buildfile.ws`, `Buildfile.workspace`.

Existing projects can keep their legacy filenames for now, but should migrate
to `Satriafile` before the transition window ends.

## Workspace cdeps

### Higher workspace limit

The workspace model now supports up to **64 projects** (previously 16), which
gives room for workspaces with many projects and cyclic cdeps.

### Grouped cdeps

Top-level groups are documented and supported:

```text
cdeps = {core,bade}, {bade,utils}
```

Every member of a group depends on every other member. Groups can be mixed
with per-project `<project>.cdeps = ...` lines; relations merge without
duplicates.

### Order-safe linking

cdeps libraries are declared in file order, which matters for static archives:

- On GNU/ELF toolchains (GCC/Clang with GNU ld, including MinGW), cdeps
  library paths are wrapped in `-Wl,--start-group` / `-Wl,--end-group`, so
  archive order and cyclic static dependencies do not break the link.
- On macOS (`ld64`), which has no `--start-group`, each cdeps archive is
  passed with `-Wl,-force_load,<archive>`. All members are linked, so order
  and cycles no longer matter; unused members may increase binary size.
- MSVC `link.exe` resolves libraries regardless of order.

The configuration cache schema version is bumped (19 -> 20) to store cdeps
library provenance.

## Hybrid language design

`design/hybrid.md` is added as a design note for multi-language support in one
project (`lang = c, cpp`, compiler and standard per language). It is listed in
`design/README.md` and `design/implement_list.md` as a plan; the feature is not
implemented yet.

## Documentation and tests

- README, command help (`src/cmd.txt`), guides, cheatsheet, field reference,
  and docs meta were updated for `Satriafile` and legacy deprecation.
- The workspace guide and field reference now document grouped cdeps and
  cdeps link ordering.
- New `tests/unit/common/satriafile.test` covers `init`, auto mode detection,
  single and workspace builds, and legacy warnings.
  `tests/unit/common/wsbuildfile_legacy.test` was rewritten for `Satriafile`.
- miniws result after the change: 5 targeted tests (`cdeps_flag`,
  `cdeps_group`, `cdeps_key_reject`, `satriafile`, `wsbuildfile_legacy`),
  86 assertions pass, 0 fail.
