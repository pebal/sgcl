[sgcl](../../README.md) › [crypto](../README.md) › [tsp](../tsp.md) › [request](README.md)

# sgcl::crypto::tsp::request::nonce

```cpp
const vector<byte>& nonce() const noexcept;
```

The nonce, the INTEGER's bytes (big-endian, minimal), which the response must repeat; empty for none.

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
    crypto::tsp::request req(string("data").as_span(), {.nonce = false});
    println("{}", req.nonce().empty());
}
```

Output:

```text
true
```

## See also

- [request_options](../tsp-request_options.md)
- [sgcl::crypto::tsp::request](README.md)
