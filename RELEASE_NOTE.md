# Release Note - satria v1.1.5

satria v1.1.5 adds portable `{user}` placeholders to archive and embedded
paths, so a `WsBuildfile` can refer to the current user's home folder or user
name without platform-specific environment variables.

## `{user}` path placeholders

Archive and embedded path settings now expand `{user}` while the
configuration is parsed:

- `/home/{user}` (and `\home\{user}`) expands to the current user's home
  directory: `$HOME` on POSIX (falling back to the password database) and
  `%USERPROFILE%` on Windows (falling back to `HOME`).
- Any other `{user}` expands to the user name: `$USER` / `$LOGNAME` on POSIX
  (falling back to the password database) and `%USERNAME%` on Windows
  (falling back to `USER`).
- Paths without a placeholder are copied unchanged.

Expanded settings cover workspace archive and embedded entries:

```text
mod.archive.dir = /home/{user}/.rupa
bademod.file = /home/{user}/.rupa/rupa_modules.tar
bademod.extract = /home/{user}/.rupa
bademod.dir = /home/{user}/.rupa
```

`archive.dir`, `embedded.<entry>.src`, `.file`, `.extract`, and archive
output `.dir` are all expanded. The workspace cache also expands
`archive.dir` when recording archive artifacts, so cache/no-op validation
tracks the resolved path. The configuration cache schema version is bumped
(18 -> 19) so old cached startup state is discarded and placeholders are
reparsed.

If the required home or user value cannot be determined, satria prints a
warning and keeps the original value instead of failing the build.

## Documentation and tests

- The embedded/archive guide, Buildfile field reference, cheatsheet, and
  documentation index document `{user}` expansion for archive and embedded
  paths.
- A new `user_placeholder` unit test verifies `/home/{user}` and `{user}`
  expansion through a workspace archive, prebuilt embedded archive path, and
  generated `EMBED_*_EXTRACT_DIR` macro.
