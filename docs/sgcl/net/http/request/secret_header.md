[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [request](README.md)

# sgcl::net::http::request::secret_header

```cpp
const crypto::secret_text& secret_header(string_view name) const noexcept;
```

The value [set_secret_header](set_secret_header.md) set under the name, compared without case; an empty
[crypto::secret_text](../../../crypto/secret_text/README.md) when none is set. The reference points into the request:
valid while the request lives and until the next `set_secret_header`, of any name, which may move the values. A
received request has no secret fields: what came in its head is a field as any, read by [header](header.md).

## Parameters

| Parameter | Description |
|---|---|
| `name` | the field's name |

## Return value

The value, or an empty `secret_text`.

## Complexity

Linear in the number of secret fields.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    net::http::request req("GET", "https://api.example/items");
    req.set_secret_header("X-Api-Key", "k3y");
    println("{}", req.secret_header("x-api-key").equals("k3y"));
    println("{}", req.secret_header("X-Other").empty());
    println("{}", req.header("X-Api-Key").empty());
}
```

Output:

```text
true
true
true
```

## See also

- [set_secret_header](set_secret_header.md): the value set
- [authorization](authorization.md): the `Authorization` secret
- [sgcl::net::http::request](README.md)
