[sgcl](../README.md) › [crypto](README.md) › [cades](cades.md)

# sgcl::crypto::cades::verify_detached

```cpp
[[nodiscard]] expected<verified, error> verify_detached(span<const byte> signature,                            // (1)
                                                        span<const byte> content,
                                                        const esig::verify_options& o = {});
[[nodiscard]] expected<verified, error> verify_detached(const req::declares<family::bytes> auto& signature,    // (2)
                                                        span<const byte> content,
                                                        const esig::verify_options& o = {});
template<class B, class E> requires req::declares<B, family::bytes>
[[nodiscard]] expected<verified, error> verify_detached(const expected<B, E>& signature,                       // (3)
                                                        span<const byte> content,
                                                        const esig::verify_options& o = {});
```

[verify](cades-verify.md) of a detached signature over the content given.

1. The signature as a `span` of bytes (a `std::vector<byte>`, a buffer of the program's): copied once, at the call,
   into a managed buffer of its length, since what the parse reads are views of the bytes.
2. The signature as an object of the [bytes](../core/family/bytes.md) family, which keeps its bytes with their owner
   (a `vector<byte>`, a `string`, a `slice<const byte>`): read where it lies, no copy.
3. An [expected](../core/expected/README.md) of such an object, passed whole
   (`verify_detached(io::read_file(p), content)`), taken as its value: read as the object of (2) is, with no `*` at
   the call; without a value, `bad_expected_access<E>` with the error's message.

## Parameters

| Parameter | Description |
|---|---|
| `signature` | a detached CAdES signature |
| `content` | the data it signs |
| `o` | the anchors, the time, the level required |

## Return value

What was established, its `content` empty, or the error.

## Complexity

Linear in the sizes.

## Exceptions

- (1–2) None: what does not verify is an error value.
- (3) `bad_expected_access<E>` with the error's message when `signature` holds no value.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // a CA and a signer it certified
    auto ca_key = crypto::p256::private_key::generate();
    auto ca = crypto::x509::create_certificate({.common_name = "Test CA", .is_ca = true},
                                               ca_key).value();
    auto key = crypto::p256::private_key::generate();
    auto signer = crypto::x509::create_certificate({.common_name = "Jan Kowalski"},
                                                   key.public_key().to_pkix_der(), ca,
                                                   ca_key).value();
    crypto::x509::certificate_pool roots;
    roots.add(ca);
    auto s = crypto::cades::sign_detached(string("Umowa").as_span(), signer, key);
    println("{}", crypto::cades::verify_detached(*s, string("Umowa!").as_span(),
                                                 {.chain = {.roots = roots}})
                      .has_value());
}
```

Output:

```text
false
```

## See also

- [verify](cades-verify.md)
- [sgcl::crypto::cades](cades.md)
