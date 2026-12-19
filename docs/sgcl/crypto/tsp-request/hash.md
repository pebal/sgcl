[sgcl](../../README.md) › [crypto](../README.md) › [tsp](../tsp.md) › [request](README.md)

# sgcl::crypto::tsp::request::hash

```cpp
hash_id hash() const noexcept;
```

The hash of the message imprint ([hash_id](../hash_id.md)).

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
    crypto::tsp::request req(string("data").as_span(), {.hash = crypto::hash_id::sha512});
    println("{}", req.hash() == crypto::hash_id::sha512);
}
```

Output:

```text
true
```

## See also

- [request_options](../tsp-request_options.md)
- [sgcl::crypto::tsp::request](README.md)
