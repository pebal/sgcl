[sgcl](../../README.md) › [crypto](../README.md) › [ed448](../ed448.md) › [private_key](README.md)

# sgcl::crypto::ed448::private_key::sign

```cpp
array<byte, 114> sign(span<const byte> message,
                      span<const byte> context = {}) const;
```

Returns the Ed448 signature of `message` under `context`, RFC 8032 §5.2.6: r = SHAKE256(dom4(0, context) ‖ prefix ‖
M, 114) mod L, R = r·B, k = SHAKE256(dom4(0, context) ‖ R ‖ A ‖ M, 114) mod L, S = r + k·s mod L, and the signature
is R ‖ S. It is deterministic: the same key, context and message give the same signature, and no random number is
drawn. The message is bytes: `sign(text.as_span())` signs a text's bytes, as `sign(bytes)` does. The context, empty
by default, binds the signature to a use (a protocol's label): it verifies only under the same context. Pure Ed448:
the message is signed as it is; [sign_prehashed](sign_prehashed.md) signs a digest of it.

The multiplication r·B goes through a table whose entries are read whole with masks, and S is computed with no branch
on the values: the nonce r, the scalar and the prefix are secret, and r and the hashes it comes from are zeroed
before the call returns. The signature is public, and comes as an `array<byte, 114>`.

## Parameters

| Parameter | Description |
|---|---|
| `message` | the message, bytes (a text through `as_span()`) |
| `context` | the context, 0 to 255 bytes; empty by default |

## Return value

The signature, 114 bytes.

## Complexity

Linear in the size of `message`, which is hashed twice, and one fixed-base multiplication.

## Exceptions

- `invalid_argument` when `context` is longer than 255 bytes;
- `logic_error` when the key was moved from.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // RFC 8032 §7.4's "1 octet (with context)": the message 0x03 under the context "foo"
    auto key = crypto::ed448::private_key::from_seed(encoding::hex::decode(
        "c4eab05d357007c632f3dbb48489924d552b08fe0c353a0d4a1f00acda"
        "2c463afbea67c5e8d2877c5e3bc397a659949ef8021e954e0a12274e"));
    auto signature = key->sign(encoding::hex::decode("03"), string("foo").as_span());
    println("{}", encoding::hex::encode(signature.as_span().first(57)));
    println("{}", encoding::hex::encode(signature.as_span().subspan(57)));
    println("{}", key->public_key().verify(encoding::hex::decode("03"), signature,
                                           string("foo").as_span()));
    println("{}", key->public_key().verify(encoding::hex::decode("03"), signature));
}
```

Output:

```text
d4f8f6131770dd46f40867d6fd5d5055de43541f8c5e35abbcd001b32a89f7d2151f7647f11d8ca2ae279fb842d607217fce6e042f6815ea00
0c85741de5c8da1144a6a1aba7f96de42505d7a7298524fda538fccbbb754f578c1cad10d54d0d5428407e85dcbc98a49155c13764e66c3c00
true
false
```

## See also

- [ed448::public_key::verify](../ed448-public_key/verify.md): the check of a signature
- [sign_prehashed](sign_prehashed.md): the signature of a digest
- [sgcl::crypto::ed448::private_key](README.md)
