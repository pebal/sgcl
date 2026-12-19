[sgcl](../README.md) › [encoding](README.md) › [settings](settings/README.md)

# sgcl::encoding::settings\<T\>::options

```cpp
#include <sgcl/encoding/settings.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    template<class T>
    class settings {
    public:
        struct options {
            string file;
            string dotenv;
            string env_prefix;
            vector<string> arguments;
            bool watch = true;
            function<void(const error&)> on_error;
        };
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::encoding::settings<T>::options` is what [load](settings/load.md) reads the settings from, the layers in the
order they lie one over the other, and how it follows the file. A plain struct: set the fields that differ.

## Member objects

| Object | Description |
|---|---|
| `file` | the file of the settings, its format by its extension; empty for none |
| `dotenv` | a `.env` file, its keys of `env_prefix` named as the environment's (`APP_SERVER__PORT`), applied in the file's order; a name of no setting is `unknown_field` (the file is the program's own); empty for none |
| `env_prefix` | the prefix of the environment's variables that are settings, `APP_`, applied in the order of their names, one of the prefix that names no setting passed over; empty for none: no variable is read |
| `arguments` | the command line's arguments that are settings, `--server.port=8080`; empty for none |
| `watch` | the file read again when it changes; `true` |
| `on_error` | called with the error of a reload that failed; none by default |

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
    o.arguments = {"--server.port", "70000"};
    println(encoding::settings<app_settings>::load(o).error().message());
}
```

Output:

```text
/server/port: more than the maximum 65535
```

## See also

- [load](settings/load.md)
- [sgcl::encoding::settings](settings/README.md)
