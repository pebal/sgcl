[sgcl](../../README.md) › [crypto](../README.md) › [tsp](../tsp.md) › [request](README.md)

# sgcl::crypto::tsp::request::certificate_requested

```cpp
bool certificate_requested() const noexcept;
```

Whether the TSA's certificate is asked into the token (certReq).

## Parameters

None.

## Return value

The value.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::tsp::request req(string("data").as_span(), {.certificate = false});
    println("{}", req.certificate_requested());
}
```

Output:

```text
false
```

## See also

- [request_options](../tsp-request_options.md)
- [sgcl::crypto::tsp::request](README.md)
