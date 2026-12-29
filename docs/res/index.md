# satria

**A simple builder for you.**

satria is a declarative build tool for C (and C++) projects. A project is
described by a `Satriafile`; satria handles compilation, dependency tracking,
incremental builds, libraries, workspaces, embedded assets, compile commands,
and packaging — with no cmake/make layer of your own.

```bash
mkdir -p hello/src
printf 'int main(void){return 0;}\n' > hello/src/main.c
cd hello && satria init && satria   # produces bin/hello
```

## Highlights

- **Workspace builds** — one `Satriafile` builds every member project in
  dependency order; `satria -w` (workspace), `satria -w NAME` (one project
  plus its closure), `satria -w release` (centralized `dist/`).
- **Releases** — tarball plus optional `.deb` (built without dpkg-deb),
  SHA-256 sidecars, reproducible-detection for GNU tar,
  `release.format = deb` adds the deb beside the tarball.
- **Fastest compression option** — `release.optimize = true` builds the
  tarball with the compressor's lowest (fastest) level; you own the size
  trade-off.
- **Trace** — `satria trace` prints strace-like `op(args) = result` lines
  (with named errnos) for diagnosing why a build did (or did not) happen.
- **No-op is real** — content fingerprints (global PATCH hash) let repeated
  builds stop at the gate: 0 compiled, 0 linked, still correct.
- **Ad-hoc compile** — `satria src/x.c -o build/x.o -b bin/x` (or `-F
  quick.conf`) behaves like the gcc command you would have typed yourself:
  no Satriafile, no `.satria` state.
- **`satria test`** — runs the unit-test suite for a fixture (`satria test
  miniws`, `-s <name>`, `-j N`, `-w` to watch); tests are written in the
  `.test` DSL, not shell.

## Start here

- [Getting Started](guide/getting-started)
- [Satriafile](guide/buildfile)
- [CLI Reference](reference/cli)
- [Cheatsheet](cheatsheet)

## Version scope

This snapshot documents **satria v1.1.5**: portable `{user}` path placeholders
in archive and embedded settings (`/home/{user}` expands to the user's home
directory, any other `{user}` to the user name), on top of hybrid workspaces
where C and C++ projects build together in one workspace (`use workspace
hybrid`, `c`/`cpp`, and per-project `<project>.lang`), library-only workspace
projects (`output.binary = false` with a library) compiled and tracked like
normal projects, ad-hoc compile (`-o`/`-b`/`-F`), `--dev`, declared project
languages (`use project c|cpp`), the native unit-test runner and `.test` DSL
on POSIX and Windows/MSVC, single-project `release.*`, and unique members in
static-library archives. Features still in flux are documented in the
repository `design/` folder. Source, issues, and the latest design notes live
on [GitHub - aidomx/satria](https://github.com/aidomx/satria).
