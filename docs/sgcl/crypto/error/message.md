[sgcl](../../README.md) › [crypto](../README.md) › [error](README.md)

# sgcl::crypto::error::message

```cpp
string message() const noexcept;
```

Returns the error as a short text in English, for a person: the text the error was made with when it has one, the
code's own words otherwise (those of [crypto_category](../crypto_category.md)), with `offset N: ` in front when the
[offset](offset.md) is not 0.

The text the error was made with, which may quote the input, goes in escaped: valid UTF-8 is kept as it is, and
what a terminal or a log would act on — the C0 controls, DEL, the C1 controls, U+2028 and U+2029, the controls of
bidirectional text — and bytes that are not UTF-8 are written as `\xHH`, each byte in two upper-case hex digits.

## Parameters

None.

## Return value

The text: `"message authentication failed"`, `"offset 17: malformed data"`, `"offset 4: DER: length past the end"`.

## Complexity

Linear in the length of the text.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // RFC 8439's key and nonce; the last byte of the tag changed
    crypto::chacha20_poly1305 aead(encoding::hex::decode(
        "808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9f"));
    auto nonce = encoding::hex::decode("070000004041424344454647");
    auto sealed = aead.seal(nonce, string("attack at dawn").as_span());
    sealed.back() ^= std::byte{1};
    auto opened = aead.open(nonce, sealed);
    println("{}", opened.error().message());

    auto pem = crypto::x25519::private_key::from_pem(string("no key here").as_span());
    println("{}", pem.error().message());
}
```

Output:

```text
message authentication failed
PEM: no private key block
```

## See also

- [code](code.md): the code, for a program
- [offset](offset.md): where in the input
- [sgcl::crypto::error](README.md)
