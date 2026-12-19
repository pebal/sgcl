[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [tsig_key](README.md)

# sgcl::net::dns::tsig_key::algorithm

```cpp
tsig_algorithm algorithm() const;
```

The key's [algorithm](../dns-tsig_algorithm.md).

## Parameters

None.

## Return value

The algorithm.

## Complexity

Constant.

## Exceptions

`std::logic_error` when the key is an empty handle (default-constructed).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    auto key = net::dns::tsig_key::generate("k.", net::dns::tsig_algorithm::hmac_sha1);
    println("{}", key.algorithm() == net::dns::tsig_algorithm::hmac_sha1);
}
```

Output:

```text
true
```

## See also

- [tsig_algorithm](../dns-tsig_algorithm.md)
- [tsig_key](README.md)
