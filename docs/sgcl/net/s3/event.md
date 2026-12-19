[sgcl](../../README.md) › [net](../README.md) › [s3](README.md)

# sgcl::net::s3::event

```cpp
#include <sgcl/net/s3/server.h>   // or <sgcl/net/s3.h>

namespace sgcl::net::s3 {
    struct event {
        enum class kind : uint8_t {
            created, removed, version_created, delete_marker_created, expired
        };

        event::kind kind = event::kind::created;
        string bucket;
        string key;
        string version_id;
        string etag;
        uint64_t size = 0;
        time::datetime time;
        string access_key;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::s3::event` is a change of an object a [server](server/README.md) made, sent once it is durable (its
description renamed into place): never for a write that did not commit. The program takes them in the server's
own task, in order — [server_options](server_options.md)' `on_event`, or the channel of
[server::events](server/events.md) — to index, replicate or notify. A queue between the writes and the program is
bounded; a full one holds the writes back by default, since a lost event breaks whatever is built from them.

## Member types

| Type | Definition |
|---|---|
| `kind` | `created` (a write in a bucket without versions), `removed` (an object or a version), `version_created` (a write in a versioned bucket), `delete_marker_created`, `expired` (by a lifecycle rule) |

## Member objects

| Member | Description |
|---|---|
| `kind` | what happened |
| `bucket`, `key` | of which object |
| `version_id` | its version; empty in a bucket without versions |
| `etag`, `size` | the version's |
| `time` | when |
| `access_key` | whose key; empty for a lifecycle's expiry and anonymous requests |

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
    net::http::test_server srv(store.handler());
    net::s3::client s3(srv.url(), {.credentials = {"demo", "demo-secret"}});
    s3.create_bucket("photos").value();
    s3.put("photos", "a.txt", "hello").value();
    auto e = events.try_receive();
    println("{} {} {}", e->key, e->size, e->kind == net::s3::event::kind::created);
}
```

Output:

```text
a.txt 5 true
```

## See also

- [server::events](server/events.md), [server_options](server_options.md)
- [s3](README.md)
