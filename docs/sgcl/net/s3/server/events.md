[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [server](README.md)

# sgcl::net::s3::server::events

```cpp
async::receive_channel<event> events() const;
```

The [events](../event.md) as a channel, for a program without `on_event`: from the first call on each change is queued, a full queue holding the writes back (or dropping, as the options say). The program receives them in a task of its own.

## Parameters

None.

## Return value

The receiving end.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net/s3.h>

using namespace sgcl;

int main() {
    net::s3::server_options so;
    so.keys.push_back({"demo", "demo-secret", {}, true});
    net::s3::server store(net::s3::storage::memory(), so);
    auto events = store.events();
    store.create_bucket("photos").value();
    net::http::test_server srv(store.handler());
    net::s3::client s3(srv.url(), {.credentials = {"demo", "demo-secret"}});
    s3.put("photos", "a.txt", "one").value();
    s3.remove("photos", "a.txt").value();
    while (auto e = events.try_receive()) {
        println("{} {}", e->key, e->kind == net::s3::event::kind::removed ? "removed" : "created");
    }
}
```

Output:

```text
a.txt created
a.txt removed
```

## See also

- [event](../event.md)
- [server](README.md)
