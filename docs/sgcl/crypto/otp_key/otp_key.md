[sgcl](../../README.md) › [crypto](../README.md) › [otp_key](README.md)

# sgcl::crypto::otp_key::otp_key

```cpp
otp_key();                                 // (1)
explicit otp_key(string_view uri);         // (2)
template<size_t N>
explicit otp_key(const char (&uri)[N]);    // (3)
otp_key(otp_key&& other) noexcept;         // (4)
otp_key(const otp_key&) = delete;          // (5)
otp_key(std::nullptr_t) = delete;          // (6)
```

1. An empty TOTP key with the default options, for the program to fill.
2. The key a URI in the program spells: what [parse](parse.md) reads, or `bad_expected_access<crypto::error>` with
   `parse`'s error. A URI from outside the program (a scanned QR code, a setting) is parsed, and its error is a value.
   The URI is given as a [string_view](../../core/aliases.md), which every text converts to: a string or a piece of one,
   a `std::string`, a `char*` or a `const char*` up to its NUL. It is read where it lies and not kept, as
   [parse](parse.md) reads it: a [secret_text](../secret_text/README.md) is given as its
   [as_string_view](../secret_text/as_string_view.md).
3. The same of a literal or an array of `char`: its characters up to its first NUL or its end, whichever comes first, so
   an array filled to the brim has no NUL and is not read past its end. The better match for an array than (2), so an
   array never decays to a pointer read to its NUL.
4. Takes the key of `other` over; `other`'s secret is left empty.
5. The secret is not copied by accident: a copy is [clone](clone.md).
6. Deleted: `crypto::otp_key(nullptr)` does not compile, nor does `crypto::otp_key(0)`, which would otherwise reach the
   URI's view.

## Parameters

| Parameter | Description |
|---|---|
| `uri` | an otpauth:// URI |
| `other` | the key taken over |

## Complexity

Linear in the length of `uri`.

## Exceptions

- (2–3) `bad_expected_access<crypto::error>` when `uri` is not a key's URI; its `error()` is `parse`'s, of the code
  `errc::malformed` or `errc::unsupported`.
- (1), (4) None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::otp_key key("otpauth://hotp/Bank:12345?secret=GEZDGNBVGY3TQOJQ&counter=9");
    println("{} {} {}", key.issuer, key.account, key.counter);
    try {
        crypto::otp_key broken("otpauth://totp/Bank:12345");
    } catch (const bad_expected_access<crypto::error>& e) {
        println(e.error().message());
    }
}
```

Output:

```text
Bank 12345 9
sgcl::crypto::otp_key: no secret
```

## See also

- [parse](parse.md): a URI from outside, into an `expected`
- [sgcl::crypto::otp_key](README.md)
