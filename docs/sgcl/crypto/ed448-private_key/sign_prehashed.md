[sgcl](../../README.md) › [crypto](../README.md) › [ed448](../ed448.md) › [private_key](README.md)

# sgcl::crypto::ed448::private_key::sign_prehashed

```cpp
array<byte, 114> sign_prehashed(span<const byte> message,
                                span<const byte> context = {}) const;
```

Returns the Ed448ph signature of `message` under `context` (RFC 8032 §5.2): the signature of PH(M) = SHAKE256(M, 64)
as [sign](sign.md) makes one, with dom4's flag 1 in place of 0. The flag keeps the two forms apart: an Ed448ph
signature never verifies as pure Ed448's, nor the other way. Ed448ph reads the message once, where pure Ed448 reads
it twice: the form for a protocol that asks for it, or a message that is a digest already in the protocol's design.

## Parameters

| Parameter | Description |
|---|---|
| `message` | the message, bytes (a text through `as_span()`) |
| `context` | the context, 0 to 255 bytes; empty by default |

## Return value

The signature, 114 bytes.

## Complexity

Linear in the size of `message`, which is hashed once, and one fixed-base multiplication.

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
    // RFC 8032 §7.5's "TEST abc": Ed448ph of "abc"
    auto key = crypto::ed448::private_key::from_seed(encoding::hex::decode(
        "833fe62409237b9d62ec77587520911e9a759cec1d19755b7da901b96d"
        "ca3d42ef7822e0d5104127dc05d6dbefde69e3ab2cec7c867c6e2c49"));
    auto signature = key->sign_prehashed(string("abc").as_span());
    println("{}", encoding::hex::encode(signature.as_span().first(57)));
    println("{}", encoding::hex::encode(signature.as_span().subspan(57)));
    println("{}", key->public_key().verify_prehashed(string("abc").as_span(), signature));
    println("{}", key->public_key().verify(string("abc").as_span(), signature));
}
```

Output:

```text
822f6901f7480f3d5f562c592994d9693602875614483256505600bbc281ae381f54d6bce2ea911574932f52a4e6cadd78769375ec3ffd1b80
1a0d9b3f4030cd433964b6457ea39476511214f97469b57dd32dbc560a9a94d00bff07620464a3ad203df7dc7ce360c3cd3696d9d9fab90f00
true
false
```

## See also

- [sign](sign.md): pure Ed448
- [ed448::public_key::verify_prehashed](../ed448-public_key/verify_prehashed.md): the check of it
- [sgcl::crypto::ed448::private_key](README.md)
