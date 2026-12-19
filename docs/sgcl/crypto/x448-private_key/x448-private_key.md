[sgcl](../../README.md) › [crypto](../README.md) › [x448](../x448.md) › [private_key](README.md)

# sgcl::crypto::x448::private_key::private_key

```cpp
private_key(private_key&& other) noexcept;    // (1)
private_key(const private_key&) = delete;     // (2)
```

1. Takes the key of `other` over and zeroes it in `other`, the secret bytes and the public key, with stores the
   compiler cannot drop. The key moved from is no key of any use until assigned again: every operation on it but the
   assignment and the destructor, `clone` and `==` included, throws `logic_error`.
2. A key is not copied by a constructor: a second one is asked for by name, with [clone](clone.md).

A key is made by the static functions: [generate](generate.md), [from_bytes](from_bytes.md),
[from_pkcs8_der](from_pkcs8_der.md), [from_pem](../mixin/private_key/from_pem.md). The destructor, `~private_key()`, zeroes the key the
same way.

## Parameters

| Parameter | Description |
|---|---|
| `other` | the key taken over |

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

#include <stdexcept>

using namespace sgcl;

int main() {
    auto key = crypto::x448::private_key::generate();
    auto peer = crypto::x448::private_key::generate();

    crypto::x448::private_key moved(std::move(key));
    println("{}", moved.shared_secret(peer.public_key()).has_value());
    try {
        key.public_key();
    } catch (const std::logic_error& e) {
        println("{}", e.what());
    }
}
```

Output:

```text
true
sgcl::crypto::x448::private_key: used after being moved from
```

## See also

- [operator=](operator_assign.md): the same for an assignment
- [clone](clone.md): a second key by name
- [sgcl::crypto::x448::private_key](README.md)
