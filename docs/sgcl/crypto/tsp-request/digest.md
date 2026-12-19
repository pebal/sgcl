[sgcl](../../README.md) › [crypto](../README.md) › [tsp](../tsp.md) › [request](README.md)

# sgcl::crypto::tsp::request::digest

```cpp
const vector<byte>& digest() const noexcept;
```

The message imprint: the hash of the data.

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
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::tsp::request req(string("data").as_span());
    println("{}", encoding::hex::encode(req.digest()));
}
```

Output:

```text
3a6eb0790f39ac87c94f3856b2dd2c5d110e6811602261a9a923d3bb23adc8b7
```

## See also

- [request_options](../tsp-request_options.md)
- [sgcl::crypto::tsp::request](README.md)
