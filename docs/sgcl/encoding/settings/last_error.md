[sgcl](../../README.md) › [encoding](../README.md) › [settings](README.md)

# sgcl::encoding::settings\<T\>::last_error

```cpp
optional<error> last_error() const noexcept;
```

The failure of the last reload of the file, while the version before it goes on; `nullopt` before any failure and
after a reload that succeeded.

## Parameters

None.

## Return value

The error, or `nullopt`.

## Complexity

Constant.

## Exceptions

None.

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
    auto cfg = encoding::settings<app_settings>::load({}).value();
    println(cfg.last_error().has_value());
}
```

Output:

```text
false
```

## See also

- [settings::options](../settings-options.md): `on_error`
- [sgcl::encoding::settings](README.md)
