# Archives and Embedded Assets

satria can build archives as workspace artifacts and can embed generated files into another binary/library.

## Archive source

An archive project can use:

```text
mod.archive.src = .
```

or `./` as its source root.

This is useful when the archive represents a module tree rather than a conventional `src/` directory.

## Archive example

```text
mod.output.binary = false
mod.archive.src = .
mod.archive.name = rupa_modules
mod.archive.with = tar, gz
mod.archive.exclude = build, dist, LICENSE, README.md, self_archive
mod.archive.dir = ../ruka/modules
```

The source root defines what is considered for archiving. Exclusion rules determine what is omitted.

Archive and embedded paths accept the `{user}` placeholder. `/home/{user}`
expands to the current user's home directory on every platform (`$HOME` on
POSIX, `%USERPROFILE%` on Windows); any other `{user}` expands to the user
name. For example:

```text
mod.archive.dir = /home/{user}/.rupa
bademod.file = /home/{user}/.rupa/rupa_modules.tar
bademod.extract = /home/{user}/.rupa
```

`.git` and `.satria` are excluded from source archives by default (the latter
keeps build state out of the archive so a no-op does not look stale).

### Tracking project content

When an archive project's content is not C source, tell satria which files are
its inputs:

```text
mod.extension = .rp
```

Freshness checks then walk only `.rp` files instead of every file under
`archive.src`. The value also becomes the default for the project's
`embedded.<n>` entries that do not set their own `.extension`.

`extension` affects tracking only. The archive contents remain governed by
`archive.pattern` and `archive.exclude`, so metadata files such as
`module.json` stay in the tarball unless they are explicitly excluded.

## Embedded files

A generated archive can be embedded into a binary/library:

```text
ruka.embedded.modules as rukamod

rukamod.file = ../rupamod/dist/rupa_modules.tar.gz
rukamod.variable = MODULES
rukamod.extract = /tmp/rupa-system
rukamod.pattern = .rp
```

Satria generates `embedded.c` and `embedded.h` in the project output
directory. The header defines a flat `Embedded` struct and the accessor API:

```c
#include <embedded.h>

const Embedded *e = getEmbed("modules"); /* NULL when the key is unknown */
if (e && e->data) {
  fwrite(e->data, 1, e->size, stdout);
}
```

`e->key` defaults to the entry name (`<alias>.key` overrides it), `e->type`
is `archive` or `asset` unless `<alias>.type` sets a label, `e->name` is the
archive file name, and `e->extract` is the `.extract` field. Iterate with
`getEmbedAt(i)` until it returns NULL.

The legacy `EMBED_*` macros (archive name, extraction directory, symbol,
end symbol, and symbol length) remain available for compatibility; their
symbols point at the arrays in the generated `embedded.c`. The file is a
normal source: it joins the fingerprint, the parallel compile, and the
library archive, so a static-library consumer reaches the embedded object
without any special linker handling (no `ld -r -b binary` is involved).
