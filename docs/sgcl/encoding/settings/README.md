[sgcl](../../README.md) › [encoding](../README.md)

# sgcl::encoding::settings\<T\>

```cpp
#include <sgcl/encoding/settings.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    template<class T>
    class settings;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::encoding::settings<T>` is the settings of a program, typed: one type described by its fields
([field_list](../../core/field_list/README.md)), filled by layers each over the one before it — the type's defaults, a file,
a `.env` file, the environment's variables of a prefix, the command line — checked, and published as an immutable
snapshot. A reader takes the current snapshot in one load, without a lock; a request at work goes on with the one it
took while a newer one is published, and the collector keeps the old one alive while anything holds it, with no RCU
and no hazard pointers. The file is watched and read again when it changes, and a new version is taken only when it
reads and checks. Viper (Go), figment (Rust) and pydantic-settings (Python) layer settings; none hands them between
threads this way.

## Rules

- **The layers**, each over the one before: the defaults of `T`; the [file](../settings-options.md), by its
  extension: JSON (`.json`, `.jsonc` with comments and trailing commas, `.json5`), YAML (`.yaml`, `.yml`), TOML
  (`.toml`), INI (`.ini`, `.cfg`, `.conf`, a section `[server]` a group, `[server.tls]` a group in a group); a `.env`
  file; the environment's variables of the prefix, `APP_SERVER__PORT` the field `port` of the field `server` (`__`
  between the names, the names in any case), applied in the order of their names, so that two of one setting in
  another case (`APP_PORT`, `APP_port`) give the same value on every run; the command line's `--server.port=8080`,
  `--server.port 8080`, and `--verbose` alone for a boolean.
- **A text is read as its field's type**: a boolean from `true`, `1`, `yes`, `on` (and their opposites), a number as
  a number, a list split at its commas, a string as it is. A name no field has is an error in the file, the `.env`
  file and the command line: a typo is not passed over. A variable of the environment that names no setting
  (`APP_ENGINE_VERSION` of another program, `APP_` alone) is passed over: the environment holds the variables of
  other programs too.
- **A YAML file's keys become JSON's**: two keys of one mapping that become one name (`1` and `'1'`, `true` and
  `'true'`) are `duplicate_key`, not the last silently kept.
- **Checked**: read into `T` as [json::as](../json/as.md) reads ([required](../../core/field_list-field/required.md) fields), then every
  constraint of [validate](../validate.md); the first failure is the error, named by its layer (the file's path,
  `env APP_PORT`, `--port`).
- **Reloads**: the file's directory is [watched](../../io/watch.md) (an editor writes a new file and renames it over
  the old one); on a change of the file the layers are read again on the blocking pool, and the new version is
  published only when it reads and checks. A failure is kept for [last_error](last_error.md) and given to `on_error`;
  the old version goes on. The watch is made by [load](load.md), so a change made right after `load` returns is seen;
  a watch that cannot be made leaves its error in `last_error`, and the settings stay at the version `load` read.
- **The end of the watch**: [close](close.md) ends it, and so does letting go: once the program holds no copy of the
  settings, a collection after that ends the watch and its descriptors close, with no `close()`.
- **The end of the versions**: when the settings ends (the program let go of every copy and a collection found it)
  or is closed, its versions end: a [receiver](get.md) sees `closed()`, and a waiting `changed()` returns `false`
  once the receiver has seen the last version; the last version stays readable through the receiver and through
  [get](get.md). A receiver does not keep the settings: a program that wants the versions keeps a copy of the
  settings as long as it wants them.
- **Copies**: a settings is a handle, one tracked word: a copy is the same settings, with the same versions and the
  same watch, and a moved-from settings is the same settings too.
- **Placement**: in encoding, which has the formats and the descriptions, and sees io (the files, the environment,
  the watch) and async (the snapshots, the task of the reloads) under it.

## How it works

With `watch` and a file, [load](load.md) watches the file's directory ([io::watch](../../io/watch.md)), on the
thread that calls it (the watch's first listing of the directory included), and starts one task that waits for the
watch's events. The task holds the settings' state by a weak pointer alone, which keeps nothing alive: for each change
of the file it takes the state for that one reload, reads every layer again on the blocking pool and publishes the
new version, and lets the state go before it waits again. So a settings the program lets go of is collected like any
other object, and its end stops the watch and closes the versions: the watch's task ends and closes its descriptors,
the reload task ends when the watch's events end, and a reload still reading the layers when the settings ends or is
closed publishes nothing and leaves `last_error` as it was. A reload costs what `load` costs, on the blocking pool;
between changes the settings cost what the [watch](../../io/watch.md) costs and one waiting task.

## Template parameters

| Parameter | Description |
|---|---|
| `T` | the settings: a type with `describe` and a default constructor |

## Member types

| Type | Definition |
|---|---|
| `error` | [encoding::error](../error/README.md) |
| `snapshot` | `tracked_ptr<const T>`: a version of the settings, which never changes |
| `options` | the layers and the reloads: [settings::options](../settings-options.md) |

## Member functions

| Function | Description |
|---|---|
| [load](load.md) | the settings of the layers, checked, watched (static) |
| [get, subscribe](get.md) | the current snapshot; a receiver of the versions |
| [last_error](last_error.md) | the failure of the last reload |
| [close](close.md) | no more reloads: the watch of the file let go of |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

struct server_settings {
    string host = "0.0.0.0";
    int port = 8080;

    void describe(field_list& f) {
        f.add("host", host);
        f.add("port", port).min(1).max(65535);
    }
};

struct app_settings {
    server_settings server;
    bool verbose = false;

    void describe(field_list& f) {
        f.add("server", server);
        f.add("verbose", verbose);
    }
};

int main() {
    io::write_file("app.toml", "verbose = true\n[server]\nport = 9000\n").value();
    encoding::settings<app_settings>::options o;
    o.file = "app.toml";
    o.arguments = {"--server.host=127.0.0.1"};
    auto cfg = encoding::settings<app_settings>::load(o).value();
    auto now = cfg.get();
    println("{}:{} {}", now->server.host, now->server.port, now->verbose);
    cfg.close();
}
```

Output:

```text
127.0.0.1:9000 true
```

## See also

- [field_list](../../core/field_list/README.md): the description of the settings
- [validate](../validate.md): the constraints checked
- [io::flags](../../io/flags/README.md): a command line of variables of their own
- [sgcl::encoding](../README.md)
