[sgcl](../../../README.md) › [net](../../README.md) › [dkim](../README.md) › [signer](README.md)

# sgcl::net::dkim::signer::algorithm

```cpp
dkim::algorithm algorithm() const;
```

The [algorithm](../algorithm.md) of the key: `rsa_sha256` for an RSA key, `ed25519_sha256` for an Ed25519 key.

## Parameters

None.

## Return value

The algorithm.

## Complexity

Constant.

## Exceptions

`std::logic_error` when the signer is an empty handle (default-constructed).

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/crypto.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>

using namespace sgcl;

int main() {
    net::dkim::signer s({.domain = "example.com", .selector = "s1",
                         .key_pem = crypto::ed25519::private_key::generate().to_pem()});
    println("{}", s.algorithm() == net::dkim::algorithm::ed25519_sha256);
}
```

Output:

```text
true
```

## See also

- [algorithm](../algorithm.md)
- [signer](README.md)
