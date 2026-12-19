[sgcl](../../../README.md) › [net](../../README.md) › [s3](../README.md) › [client](README.md)

# sgcl::net::s3::client::client

```cpp
explicit client(string_view endpoint, const options& o = {});    // (1)
client(std::nullptr_t, const options& o = {}) = delete;          // (2)
client(const client&) noexcept = default;                        // (3)
```

1. A client of the service at the endpoint: `"https://s3.eu-central-1.amazonaws.com"`, `"http://127.0.0.1:9000"`,
   `"https://<account>.r2.cloudflarestorage.com"`; a path of the endpoint goes before every bucket. The endpoint is
   given as a [string_view](../../../core/aliases.md), which every text converts to: a string or a piece of one, a
   `std::string`, a literal or another array of `char`, a `char*` or a `const char*`, each read to its NUL as std
   reads it. It is read as a URL, and its scheme, host and path are kept, never the text.
2. Deleted: `net::s3::client(nullptr)` does not compile, nor does `net::s3::client(0)`, alone or with options, which
   would otherwise reach the endpoint's view.
3. A handle of the same client.

## Parameters

| Parameter | Description |
|---|---|
| `endpoint` | the service's URL, `http://` or `https://` |
| `o` | the credentials, the region, the addressing, the HTTP client, the retries |

## Complexity

Constant.

## Exceptions

- (1) `invalid_argument` for an endpoint that is not an `http://` or `https://` URL.
- (3) None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/s3.h>

using namespace sgcl;

int main() {
    net::s3::client s3("http://127.0.0.1:9000", {.credentials = {"minio", "minio123"}});
    string url = s3.presign_get("photos", "a.txt").value();
    println("{}", url.as_string_view().starts_with("http://127.0.0.1:9000/photos/a.txt?"));
}
```

Output:

```text
true
```

## See also

- [options](../options.md)
- [client](README.md)
