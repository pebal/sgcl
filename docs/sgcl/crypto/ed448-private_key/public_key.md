[sgcl](../../README.md) › [crypto](../README.md) › [ed448](../ed448.md) › [private_key](README.md)

# sgcl::crypto::ed448::private_key::public_key

```cpp
ed448::public_key public_key() const;
```

Returns the public key, the one that verifies the key's signatures. It was computed when the key was made, A = s·B
by the constant-time fixed-base multiplication, and is kept as its 57 bytes; this is a copy.

## Parameters

None.

## Return value

The [public key](../ed448-public_key/README.md).

## Complexity

Constant.

## Exceptions

`logic_error` when the key was moved from.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // RFC 8032 §7.4's "1 octet" key
    auto key = crypto::ed448::private_key::from_seed(encoding::hex::decode(
        "c4eab05d357007c632f3dbb48489924d552b08fe0c353a0d4a1f00acda"
        "2c463afbea67c5e8d2877c5e3bc397a659949ef8021e954e0a12274e"));
    crypto::ed448::public_key published = key->public_key();
    println("{}", encoding::hex::encode(published.bytes()));
    println("{}", published.verify(string("a message").as_span(),
                                   key->sign(string("a message").as_span())));
}
```

Output:

```text
43ba28f430cdff456ae531545f7ecd0ac834a55d9358c0372bfa0c6c6798c0866aea01eb00742802b8438ea4cb82169c235160627b4c3a9480
true
```

## See also

- [sign](sign.md): what it verifies
- [ed448::public_key](../ed448-public_key/README.md)
- [sgcl::crypto::ed448::private_key](README.md)
