[sgcl](../../README.md) › [net](../README.md) › [sigv4](README.md)

# sgcl::net::sigv4::signature_of

```cpp
string signature_of(const net::http::request& r);
```

The signature a signed request carries in its `Authorization` field: the seed of [chunked_writer](chunked_writer.md).

## Parameters

| Parameter | Description |
|---|---|
| `r` | the request |

## Return value

The 64 hex digits; empty for a request not signed.

## Complexity

Linear in the field.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>
#include <sgcl/net/s3.h>
#include <sgcl/time.h>

using namespace sgcl;

int main() {
    net::http::request r("GET", "https://example.com/");
    println("\"{}\"", net::sigv4::signature_of(r));
}
```

Output:

```text
""
```

## See also

- [sign](sign.md)
- [sigv4](README.md)
