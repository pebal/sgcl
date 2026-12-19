[sgcl](../../README.md) › [encoding](../README.md) › [settings](README.md)

# sgcl::encoding::settings\<T\>::load

```cpp
static expected<settings, error> load(const options& o);                        // (1)
static expected<settings, error> load(const options& o, const mapper<T>& m);    // (2)
```

The settings of the layers the [options](../settings-options.md) name, each over the one before it, read into `T`
and checked by the [rules](README.md#rules), and published as the first snapshot. With `watch` and a file, the
file's directory is watched from this call on, so a change made right after `load` returns is seen, and every version
of the file that reads and checks is published, until [close](close.md) or until the program lets go of its last copy of
the settings ([how it works](README.md#how-it-works)). A watch that cannot be made fails no `load`: its error is kept
for [last_error](last_error.md).

1. By `T`'s default view, `describe`.
2. Through a [mapper](../../core/mapper/README.md) of `T`: the names of the layers are its writable entries, set
   through their setters (a refusal is the error of the layer, `invalid_value`); a group set by a setter is set by
   the file alone. The mapper is kept for the reloads.

## Parameters

| Parameter | Description |
|---|---|
| `o` | the layers and the reloads |
| `m` | (2) the mapper the settings are read through |

## Return value

The settings, or the [error](../error/README.md) of the first layer that does not read, named by the layer (the
file's path, `env APP_SERVER__PORT`, `--server.port`): `io` for a file that does not open, a format's own error,
`unsupported_encoding` for an extension of no format, `duplicate_key` for two keys of a YAML mapping that become one
name, `unknown_field` for a name no field has (but for a variable of the environment, which is passed over),
`type_mismatch` for a text its field's type does not read, `syntax` for an argument that is no `--name`; then the
error of the check: `missing_field`, `invalid_value`.

## Complexity

Linear in the size of the layers; with a watch, also in the entries of the file's directory, which the watch lists
once on this thread.

## Exceptions

- What the description throws.
- `std::system_error` when a thread the watch needs cannot be started: the thread of io's reactor, which the
  watch's first use starts ([io::watch](../../io/watch.md)), or a worker of the task of the reloads
  ([async::go](../../async/go.md)).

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
    encoding::settings<app_settings>::options o;
    o.arguments = {"--verbose", "--server.port", "8443"};
    auto cfg = encoding::settings<app_settings>::load(o).value();
    println("{} {}", cfg.get()->server.port, cfg.get()->verbose);
    o.arguments = {"--server.prot=1"};
    println(encoding::settings<app_settings>::load(o).error().message());
}
```

Output:

```text
8443 true
--server.prot: no setting of that name
```

## See also

- [settings::options](../settings-options.md)
- [sgcl::encoding::settings](README.md)
