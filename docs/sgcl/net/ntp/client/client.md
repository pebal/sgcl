[sgcl](../../../README.md) › [net](../../README.md) › [ntp](../README.md) › [client](README.md)

# sgcl::net::ntp::client::client

```cpp
client();                                                        // (1)
explicit client(const string& server, const options& o = {});    // (2)
client(const client&) noexcept;                                  // (3), implicitly declared
```

1. A client of `pool.ntp.org`, without NTS.
2. A client of `server` with the options of every query: the timeout, the stop, and NTS with its TLS settings.
3. The same client: a copy of the handle, sharing the keys and the cookies.

(1–2) make the client's state and nothing else: no lookup, no socket; the first [query](query.md) makes the key
exchange.

## Parameters

| Parameter | Description |
|---|---|
| `server` | `"host[:123]"`; with `o.nts`, the key exchange's `"host[:4460]"` |
| `o` | the timeout, the stop, `nts` and its `tls` ([options](../options.md)) |

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/ntp.h>

using namespace sgcl;

int main() {
    net::ntp::client nts("time.cloudflare.com", {.nts = true});
    println("{} {}", bool(nts), nts.cookies());
}
```

Output:

```text
true 0
```

## See also

- [query, async_query](query.md)
- [client](README.md)
