# Release Note - satria v1.1.6

satria v1.1.6 fixes a stale `build.log`: a build that ends without a warning or
error now leaves no old diagnostics behind, so `satria --log` never shows a
message from an earlier build.

## `build.log` cleanup

When `log = true`, satria relays compiler stderr through a pipe and writes only
lines that look like diagnostics. Before this release the file was never
removed, so a warning that was already fixed stayed visible in `satria --log`.

Now the relay removes `.satria/build.log` when the build starts:

- A build with a warning or error writes a fresh file, as before.
- A build without diagnostics leaves no file, and `satria --log` answers
  `build.log belum tersedia`.
- A failed build still appends the `satria: build failed (exit status N)`
  line.

The file is removed at the start of the build, not truncated at the end,
because the relay and the captured compiler output both open the file in
append mode.

## Documentation and tests

- `design/startup.md` and a new `maps/build-log.md` record the cleanup step.
- `build_log` unit test (`tests/unit/common/build_log.test`) now requires the
  file to be absent after a no-op build that follows a warning build. Suite
  result: 17 pass, 0 fail.

## Other changes

- Docs site: sidebar and footer layout tidied, and a relative path import
  removed from `docs/serve.rp`.
- Docs CI installs `libpq-dev` and `libmariadb-dev` for the rupa language
  toolchain.
