[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [webhook](../webhook.md) › [verifier](README.md)

# sgcl::net::http::webhook::operator==, operator!= (sgcl::net::http::webhook::verifier)

```cpp
friend bool operator==(const verifier& a, const verifier& b) noexcept;
```

Checks whether `a` and `b` are handles of the same secrets and settings: copies of one handle, not two verifiers made apart, even of the same options. `a != b` is `!(a == b)`, rewritten by the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the handles to compare |

## Return value

`true` when the two share what they keep of the options; `false` otherwise.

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
    net::http::webhook::verifier check({.secrets = {net::http::webhook::make_secret()}});
    net::http::webhook::verifier copy = check;
    net::http::webhook::verifier other({.secrets = {net::http::webhook::make_secret()}});
    println("{} {} {}", check == copy, check == other, check != other);
}
```

Output:

```text
true false true
```

## See also

- [(constructor)](webhook-verifier.md)
- [sgcl::net::http::webhook::verifier](README.md)
