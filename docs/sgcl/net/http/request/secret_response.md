[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [request](README.md)

# sgcl::net::http::request::secret_response

```cpp
bool secret_response() const noexcept;
```

Whether [set_secret_response](set_secret_response.md) marked the response's body as a secret; `false` by default. A
received request is never marked.

## Parameters

None.

## Return value

The mark.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    net::http::request req("POST", "https://login.example/token");
    println("{}", req.secret_response());
    req.set_secret_response();
    println("{}", req.secret_response());
}
```

Output:

```text
false
true
```

## See also

- [set_secret_response](set_secret_response.md): the mark set
- [response::secret_text](../response/secret_text.md): the body read as a secret
- [sgcl::net::http::request](README.md)
