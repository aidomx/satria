# mini_windows

Workspace fixture for Windows-specific `Satriafile` rules (legacy `WsBuildfile` name)
(`todos/30_11_2026.md`): `flags.windows`, `defines.windows`,
`library.windows`, and `std.cl` alongside the global values.

- `tests/unit/common/mini_windows_posix.test` (`@requires cold posix`)
  builds the project on POSIX and checks that `APP_ON_WINDOWS` is **not**
  applied.
- `tests/unit/common/mini_windows.test` (`@requires cold windows`)
  builds and runs the binary on Windows/MSVC, checking that the Windows
  define is applied and the executable is produced.

Run on the target platform from the repository root:

```bash
bin/satria test mini_windows -j4
```

On Linux the Windows-only test reports PRECONDITION, not PASS.
