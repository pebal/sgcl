[sgcl](../../README.md) › [crypto](../README.md) › [ed448](../ed448.md) › [public_key](README.md)

# sgcl::crypto::ed448::public_key::verify

```cpp
[[nodiscard]] bool verify(span<const byte> message, span<const byte> signature,
                          span<const byte> context = {}) const noexcept;
```

Checks whether `signature` is this key's Ed448 signature of `message` under `context`, RFC 8032 §5.2.7: R must be
the canonical encoding of a point on the curve, S must be below the group order L, k = SHAKE256(dom4(0, context) ‖ R
‖ A ‖ M, 114) mod L, and the equation is the cofactored one, [4][S]B = [4]R + [4][k]A. The message is bytes:
`verify(text.as_span(), signature)` verifies a text's bytes. A signature made under another context, or by
[sign_prehashed](../ed448-private_key/sign_prehashed.md), does not verify here.

Everything here is public — the key, the message, the signature — and the verification takes branches on it, as
every implementation's does.

## How it works

The key's 57 bytes are decoded to a point, and R's too; [S]B − [k]A is one chain of 446 doublings with the width-5
NAF digits of S and k (about 75 non-zero each) adding odd multiples of B, from a table, and of A, eight made for the
call; the result is multiplied by the cofactor and compared with [4]R. The message is read once. Nothing is allocated
on the heap.

## Parameters

| Parameter | Description |
|---|---|
| `message` | the message signed, bytes (a text through `as_span()`) |
| `signature` | the signature, 114 bytes: R and S |
| `context` | the context it was signed under; empty by default |

## Return value

`true` when the signature is the key's signature of the message under the context; `false` otherwise, for a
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
    // RFC 8032 §7.4's "1 octet": the public key, the message 0x03 and its signature
    auto key = crypto::ed448::public_key::from_bytes(encoding::hex::decode(
        "43ba28f430cdff456ae531545f7ecd0ac834a55d9358c0372bfa0c6c67"
        "98c0866aea01eb00742802b8438ea4cb82169c235160627b4c3a9480"));
    vector<byte> signature = encoding::hex::decode(
        "26b8f91727bd62897af15e41eb43c377efb9c610d48f2335cb0bd00878"
        "10f4352541b143c4b981b7e18f62de8ccdf633fc1bf037ab7cd779805e"
        "0dbcc0aae1cbcee1afb2e027df36bc04dcecbf154336c19f0af7e0a647"
        "2905e799f1953d2a0ff3348ab21aa4adafd1d234441cf807c03a00");
    auto message = encoding::hex::decode("03");
    println("{}", key->verify(message, signature));
    println("{}", key->verify(message, signature, string("foo").as_span()));

    signature[113] ^= byte{0x80};  // S past L
    println("{}", key->verify(message, signature));
    println("{}", key->verify(message, signature.as_slice().subslice(0, 113)));
}
```

Output:

```text
true
false
false
false
```

## See also

- [ed448::private_key::sign](../ed448-private_key/sign.md): the signature
- [verify_prehashed](verify_prehashed.md): the check of an Ed448ph signature
- [sgcl::crypto::ed448::public_key](README.md)
