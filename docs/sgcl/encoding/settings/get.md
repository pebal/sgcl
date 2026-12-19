[sgcl](../../README.md) › [encoding](../README.md) › [settings](README.md)

# sgcl::encoding::settings\<T\>::get, subscribe

```cpp
snapshot get() const noexcept;                                    // (1)
typename async::watch<T>::receiver subscribe() const noexcept;    // (2)
```

1. The current snapshot: one load, no lock. It never changes, and stays alive as long as it is held, however many
   versions are published after it.
2. A [receiver](../../async/watch-receiver/README.md) of the versions, which has seen the current one:
   `co_await r.changed()` in a task, `r.changed().wait()` on a thread, waits for the next. A receiver does not keep
   the settings: a program that wants the versions keeps a copy of the settings as long as it wants them. When the
   settings ends (the program let go of every copy and a collection found it) or is [closed](close.md), its versions
   end: the receiver sees `closed()`, a waiting `changed()` returns `false` once the receiver has seen the last
   version, and the last version stays readable through the receiver (`load()`) and through (1).

## Parameters

None.

## Return value

The snapshot; the receiver.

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
    auto first = cfg.get();
    auto r = cfg.subscribe();
    println("{} {} {}", first->server.host, first->server.port, r.version());
}
```

Output:

```text
0.0.0.0 8080 0
```

## See also

- [load](load.md)
- [sgcl::encoding::settings](README.md)
