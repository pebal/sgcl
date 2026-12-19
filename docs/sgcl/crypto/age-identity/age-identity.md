[sgcl](../../README.md) › [crypto](../README.md) › [age](../age.md) › [identity](README.md)

# sgcl::crypto::age::identity::identity

```cpp
template<class K>
explicit identity(K key) noexcept(std::same_as<K, x25519::private_key>);    // (1)
identity(identity&& other) noexcept;                                        // (2)
identity(const identity&) = delete;                                         // (3)
```

1. The identity of a private key of the module, moved in, a [family::private_key](../family/private_key.md) of a kind
   age decrypts with: an X25519 identity of an X25519 key; an SSH Ed25519 identity of an Ed25519 key, its X25519 scalar the
   first half of SHA-512 of its seed, as Ed25519 signs with; an SSH RSA identity of an RSA key. It takes part only
   when `K` is one of these three kinds, which it asks before the family: a key of another kind, a private key of the
   program's own among them, does not compile. `noexcept` for an X25519 key.
2. Takes the key of `other` over.
3. The key is not copied by accident: a copy is [clone](clone.md).

## Parameters

| Parameter | Description |
|---|---|
| `key` | the private key, moved in |
| `other` | the identity whose key is taken over |

## Complexity

(1) one SHA-512 for an Ed25519 key; otherwise constant.

## Exceptions

- (1) `invalid_argument` for an RSA key of fewer than 2048 bits.
- (2) None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

#include <concepts>

using namespace sgcl;

int main() {
    crypto::age::identity id(crypto::x25519::private_key::generate());
    auto file = crypto::age::encrypt(string("x").as_span(), id.to_recipient());
    println("{}", string(crypto::age::decrypt(file, id).value()));
    println("{} {}", std::constructible_from<crypto::age::identity, crypto::ed25519::private_key>,
            std::constructible_from<crypto::age::identity, crypto::p256::private_key>);
}
```

Output:

```text
x
true false
```

## See also

- [generate](generate.md): a new X25519 identity
- [to_recipient](to_recipient.md): its recipient
- [sgcl::crypto::age::identity](README.md)
