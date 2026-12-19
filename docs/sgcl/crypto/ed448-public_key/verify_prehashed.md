[sgcl](../../README.md) › [crypto](../README.md) › [ed448](../ed448.md) › [public_key](README.md)

# sgcl::crypto::ed448::public_key::verify_prehashed

```cpp
[[nodiscard]] bool verify_prehashed(span<const byte> message,
                                    span<const byte> signature,
                                    span<const byte> context = {}) const noexcept;
```

Checks whether `signature` is this key's Ed448ph signature of `message` under `context` (RFC 8032 §5.2): the check of
[verify](verify.md) over SHAKE256(message, 64), with dom4's flag 1. A pure Ed448 signature does not verify here, nor
an Ed448ph one under another context.

## Parameters

| Parameter | Description |
|---|---|
| `message` | the message signed, bytes (a text through `as_span()`) |
| `signature` | the signature, 114 bytes: R and S |
| `context` | the context it was signed under; empty by default |

## Return value

`true` when the signature is the key's Ed448ph signature of the message under the context; `false` otherwise, for a
signature of another length than 114, and for a context longer than 255 bytes.

## Complexity

Linear in the size of `message`, and one double-scalar multiplication.

## Exceptions

None.

## Notes

`[[nodiscard]]`: a check whose result is dropped was never made, and the compiler warns.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // RFC 8032 §7.5's "TEST abc": the public key, "abc" and its Ed448ph signature
    auto key = crypto::ed448::public_key::from_bytes(encoding::hex::decode(
        "259b71c19f83ef77a7abd26524cbdb3161b590a48f7d17de3ee0ba9c52"
        "beb743c09428a131d6b1b57303d90d8132c276d5ed3d5d01c0f53880"));
    auto signature = encoding::hex::decode(
        "822f6901f7480f3d5f562c592994d9693602875614483256505600bbc2"
        "81ae381f54d6bce2ea911574932f52a4e6cadd78769375ec3ffd1b801a"
        "0d9b3f4030cd433964b6457ea39476511214f97469b57dd32dbc560a9a"
        "94d00bff07620464a3ad203df7dc7ce360c3cd3696d9d9fab90f00");
    println("{}", key->verify_prehashed(string("abc").as_span(), signature));
    println("{}", key->verify(string("abc").as_span(), signature));
    println("{}",
            key->verify_prehashed(string("abc").as_span(), signature, string("foo").as_span()));
}
```

Output:

```text
true
false
false
```

## See also

- [ed448::private_key::sign_prehashed](../ed448-private_key/sign_prehashed.md): the signature
- [verify](verify.md): the check of a pure Ed448 signature
- [sgcl::crypto::ed448::public_key](README.md)
