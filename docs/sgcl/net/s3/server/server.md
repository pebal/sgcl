[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [server](README.md)

# sgcl::net::s3::server::server

```cpp
server(const storage& st, const server_options& o);    // (1)
server(const server&) noexcept = default;              // (2)
```

1. A server over the storage, of the options: its keys, hook, region, limits, keys of encryption, events, lifecycle,
   CORS. Every key needs a secret: an empty one, a valid HMAC key anyone could sign with, is refused before anything
   is made. The task of the events (with `on_event`) and the lifecycle's timer start here.
2. A handle of the same server.

## Parameters

| Parameter | Description |
|---|---|
| `st` | the [storage](../storage/README.md) |
| `o` | the [server_options](../server_options.md) |

## Complexity

Constant.

## Exceptions

- (1) `std::invalid_argument` for a key with an empty secret ("s3::server: a key with an empty secret"), a master key
  that is not 32 bytes, or `encrypt_all` without one.
- (2) None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net/s3.h>

using namespace sgcl;

int main() {
    net::s3::server store(net::s3::storage::memory(), {});
    store.create_bucket("photos").value();
    println("{}", store.events_dropped());
}
```

Output:

```text
0
```

## See also

- [server_options](../server_options.md)
- [server](README.md)
