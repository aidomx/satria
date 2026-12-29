# Ninja Satriafile Import

satria can import an existing Ninja build file (`build.ninja`) and convert it
into a satria `Satriafile`.

There are two modes:

- `-xf` — convert and use temporarily, without saving the generated Satriafile.
- `-xcf` — convert and save the generated Satriafile.

## `satria -xf`

Use `-xf` when the Ninja build file should only be used for the current
command.

```sh
satria -xf nbuild/build.ninja
```

satria converts the Ninja file to a temporary Satriafile, uses it for the
requested operation, and removes the temporary file afterward.

The existing `Satriafile` is not modified.

This is useful when:

- testing an existing Ninja project with satria;
- comparing satria against another build system;
- running a one-off build without changing the project;
- using `clean` or another satria command with an imported Ninja file.

For example:

```sh
satria -xf nbuild/build.ninja clean
```

The conversion is temporary and the generated Satriafile is removed after
the command finishes.

## `satria -xcf`

Use `-xcf` when the Ninja build file should become the project's satria
Satriafile.

```sh
satria -xcf nbuild/build.ninja
```

The generated configuration is saved as:

```text
Satriafile
```

If a `Satriafile` already exists, satria asks for confirmation before replacing
it. Declining the confirmation leaves the existing Satriafile unchanged.

After saving, the generated Satriafile can be used normally:

```sh
satria
```

## Difference

| Command | Convert | Use converted config | Save `Satriafile` |
|---|---:|---:|---:|
| `satria -xf nbuild/build.ninja` | yes | yes | no |
| `satria -xcf nbuild/build.ninja` | yes | yes | yes |

Conceptually:

```text
-xf

build.ninja
    |
    v
temporary Satriafile
    |
    v
satria operation
    |
    v
temporary Satriafile removed
```

```text
-xcf

build.ninja
    |
    v
Satriafile
    |
    v
satria operation
```

The `-xf` mode is therefore the non-destructive import path, while `-xcf`
is the persistent conversion path.
