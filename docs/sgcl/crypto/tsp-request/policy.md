[sgcl](../../README.md) › [crypto](../README.md) › [tsp](../tsp.md) › [request](README.md)

# sgcl::crypto::tsp::request::policy

```cpp
const string& policy() const noexcept;
```

The policy asked (reqPolicy), an OID; empty for none: the TSA's default.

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
    crypto::tsp::request req(string("data").as_span(), {.policy = "1.3.6.1.4.1.99999.1"});
    println("{}", req.policy());
}
```

Output:

```text
1.3.6.1.4.1.99999.1
```

## See also

- [request_options](../tsp-request_options.md)
- [sgcl::crypto::tsp::request](README.md)
