[sgcl](../../README.md) › [encoding](../README.md) › [settings](README.md)

# sgcl::encoding::settings\<T\>::close

```cpp
void close() const noexcept;
```

No more reloads: the file is no longer watched, and the versions end. The settings stop holding the watch of the file
at the call: its task ends on its own and closes the watch's descriptors, without a wait. A [receiver](get.md) sees
`closed()`, and a waiting `changed()` returns `false` once the receiver has seen the last version; the current version
stays readable through the receivers and through [get](get.md). A reload still reading the layers publishes nothing and
leaves [last_error](last_error.md) as it was. Every copy is the same settings, closed too; a second close does nothing.
It may be called on any thread, from a task too. Without `close()`, the watch ends when the program holds no copy any
more, at the collection ([how it works](README.md#how-it-works)).

## Parameters

None.

## Return value

None.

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
    auto r = cfg.subscribe();
    cfg.close();
    println("{} {} {}", r.closed(), r.changed().wait(), cfg.get()->server.port);
}
```

Output:

```text
true false 8080
```

## See also

- [load](load.md)
- [sgcl::encoding::settings](README.md)
