[sgcl](../../../README.md) › [net](../../README.md) › [saml](../README.md) › [identity_provider](README.md)

# sgcl::net::saml::identity_provider::fetch, async_fetch

```cpp
static expected<identity_provider, io::error> fetch(const string& url, const net::http::client& c = {});
static async::task<expected<identity_provider, io::error>> async_fetch(string url, net::http::client c = {}) noexcept;
```

An IdP of its metadata fetched over HTTPS with the program's client (its roots, its proxy), at most 8 MB, and [parsed](parse.md). The metadata's own signature is not checked: its HTTPS is what it is trusted by.

`fetch` waits on the calling thread; a task awaits `async_fetch`.

## Parameters

| Parameter | Description |
|---|---|
| `url` | the metadata's URL |
| `c` | the HTTP client |

## Return value

The IdP; `net::errc::http_status` for a status other than 2xx, what [parse](parse.md) gives, the transport's errors.

## Complexity

One request; linear in the metadata.

## Exceptions

- The blocking form: `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.
- The `async_` form: none.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/saml.h>

using namespace sgcl;

int main() {
    auto idp = net::saml::identity_provider::fetch("https://idp.example.com/metadata");
    println("{}", idp.has_value());
}
```

Sample output:

```text
false
```

## See also

- [parse](parse.md)
- [identity_provider](README.md)
