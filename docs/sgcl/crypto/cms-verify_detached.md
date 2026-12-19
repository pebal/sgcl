[sgcl](../README.md) › [crypto](README.md) › [cms](cms.md)

# sgcl::crypto::cms::verify_detached

```cpp
[[nodiscard]]
expected<verified, error> verify_detached(span<const byte> signed_data,                            // (1)
                                          span<const byte> content) noexcept;
[[nodiscard]]
expected<verified, error> verify_detached(span<const byte> signed_data,                            // (2)
                                          span<const byte> content,
                                          const verify_options& o) noexcept;
[[nodiscard]]
expected<verified, error> verify_detached(const req::declares<family::bytes> auto& signed_data,    // (3)
                                          span<const byte> content) noexcept;
[[nodiscard]]
expected<verified, error> verify_detached(const req::declares<family::bytes> auto& signed_data,    // (4)
                                          span<const byte> content,
                                          const verify_options& o) noexcept;
template<class B, class E> requires req::declares<B, family::bytes>
[[nodiscard]]
expected<verified, error> verify_detached(const expected<B, E>& signed_data,                       // (5)
                                          span<const byte> content);
template<class B, class E> requires req::declares<B, family::bytes>
[[nodiscard]]
expected<verified, error> verify_detached(const expected<B, E>& signed_data,                       // (6)
                                          span<const byte> content,
                                          const verify_options& o);
```

A detached SignedData (one without its content, `sign_options::detached`, S/MIME's `multipart/signed`) verified over the content given, as [verify](cms-verify.md) verifies one that carries it.

- (1–2) The SignedData as a `span` of bytes (a `std::vector<byte>`, a buffer of the program's): copied once, at the
  call, into a managed buffer of its length, since what the parse reads are views of the bytes.
- (3–4) The SignedData as an object of the [bytes](../core/family/bytes.md) family, which keeps its bytes with their
  owner (a `vector<byte>`, a `string`, a `slice<const byte>`): read where it lies, no copy.
- (5–6) An [expected](../core/expected/README.md) of such an object, passed whole
  (`verify_detached(io::read_file(p), content)`), taken as its value: read as the object of (3–4) is, with no `*`
  at the call; without a value, `bad_expected_access<E>` with the error's message.

## Parameters

| Parameter | Description |
|---|---|
| `signed_data` | the ContentInfo of a detached SignedData |
| `content` | the content it signs |
| `o` | (2, 4, 6) as [verify](cms-verify.md)'s ([verify_options](cms-verify_options.md)) |

## Return value

As [verify](cms-verify.md)'s; `errc::malformed` for a SignedData that carries its own content.

## Complexity

As [verify](cms-verify.md)'s.

## Exceptions

- (1–4) None.
- (5–6) `bad_expected_access<E>` with the error's message when `signed_data` holds no value.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/crypto/smime.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // a CA and a leaf of S/MIME it issued (a program reads its own from files or a .p12)
    auto ca_key = crypto::p256::private_key::generate();
    crypto::x509::certificate_template ct;
    ct.common_name = "Example CA";
    ct.is_ca = true;
    auto ca = crypto::x509::create_certificate(ct, ca_key).value();
    auto key = crypto::p256::private_key::generate();
    crypto::x509::certificate_template lt;
    lt.common_name = "alice";
    lt.email_addresses = {"alice@example.test"};
    lt.ext_key_usages = {crypto::x509::ext_key_usage::email_protection};
    auto alice = crypto::x509::create_certificate(lt, key.public_key().to_pkix_der(), ca,
                                                  ca_key).value();
    crypto::cms::verify_options trust;
    trust.chain.roots = crypto::x509::certificate_pool();
    trust.chain.roots->add(ca);
    auto signature =
        crypto::cms::sign(string("an archive's bytes").as_span(), alice, key,
                          {.detached = true}).value();
    println("{}",
            bool(crypto::cms::verify_detached(signature, string("an archive's bytes").as_span(),
                                              trust)));
    println("{}",
            bool(crypto::cms::verify_detached(signature, string("other bytes").as_span(), trust)));
}
```

Output:

```text
true
false
```

## See also

- [verify](cms-verify.md)
- [sgcl::crypto::cms](cms.md)
