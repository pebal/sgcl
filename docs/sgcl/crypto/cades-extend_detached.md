[sgcl](../README.md) › [crypto](README.md) › [cades](cades.md)

# sgcl::crypto::cades::extend_detached

```cpp
expected<vector<byte>, error> extend_detached(span<const byte> signature, span<const byte> content,    // (1)
                                              const esig::sign_options& o);
expected<vector<byte>, error> extend_detached(const req::declares<family::bytes> auto& signature,      // (2)
                                              span<const byte> content,
                                              const esig::sign_options& o);
template<class B, class E> requires req::declares<B, family::bytes>
expected<vector<byte>, error> extend_detached(const expected<B, E>& signature,                         // (3)
                                              span<const byte> content,
                                              const esig::sign_options& o);
```

[extend](cades-extend.md) of a detached signature, its content given: the archive time-stamp's input holds it.

1. The signature as a `span` of bytes (a `std::vector<byte>`, a buffer of the program's): copied once, at the call,
   into a managed buffer of its length, since what the parse reads are views of the bytes.
2. The signature as an object of the [bytes](../core/family/bytes.md) family, which keeps its bytes with their owner
   (a `vector<byte>`, a `string`, a `slice<const byte>`): read where it lies, no copy.
3. An [expected](../core/expected/README.md) of such an object, passed whole
   (`extend_detached(io::read_file(p), content, o)`), taken as its value: read as the object of (2) is, with no `*`
   at the call; without a value, `bad_expected_access<E>` with the error's message.

## Parameters

| Parameter | Description |
|---|---|
| `signature` | a detached CAdES signature |
| `content` | the data it signs |
| `o` | the [level](esig-level.md) raised to, the stamper, the validation data, the certificates beyond the signature's |

## Return value

The DER of the raised signature, or the error.

## Complexity

Linear in the sizes of the signature and of the content given: at most 64 SignerInfos (more: `errc::unsupported`); B-T a time-stamp for each SignerInfo that lacks one; B-LT the SignedData's certificates read once for all SignerInfos, each SignerInfo's signer looked up by its sid, the chains' data gathered per SignerInfo (`o.revocation` called for each chain), certificates and revocation data added once each; B-LTA the digest of the content given and the certificates' and CRLs' hashes made once for all SignerInfos, then per SignerInfo its unsigned attributes' hashes, its fields and one archive time-stamp.

## Exceptions

- (1–3) `std::invalid_argument` for a level of `b_t` or above without `o.timestamps`.
- (3) `bad_expected_access<E>` with the error's message when `signature` holds no value.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // a CA, a signer and a TSA it certified
    auto ca_key = crypto::p256::private_key::generate();
    auto ca = crypto::x509::create_certificate({.common_name = "Test CA", .is_ca = true},
                                               ca_key).value();
    auto key = crypto::p256::private_key::generate();
    auto signer = crypto::x509::create_certificate({.common_name = "Jan Kowalski"},
                                                   key.public_key().to_pkix_der(), ca,
                                                   ca_key).value();
    auto tsa_key = crypto::p256::private_key::generate();
    auto tsa = crypto::x509::create_certificate(
        {.common_name = "Test TSA",
         .ext_key_usages = {crypto::x509::ext_key_usage::time_stamping},
         .critical_ext_key_usage = true},
        tsa_key.public_key().to_pkix_der(), ca, ca_key).value();
    auto stamper = crypto::tsp::local_stamper(tsa, tsa_key, {.policy = "1.3.6.1.4.1.99999.1"});
    crypto::x509::certificate_pool roots;
    roots.add(ca);
    auto s = crypto::cades::sign_detached(string("Umowa").as_span(), signer, key);
    auto t =
        crypto::cades::extend_detached(*s, string("Umowa").as_span(),
                                       {.level = crypto::esig::level::b_t, .timestamps = stamper});
    auto v =
        crypto::cades::verify_detached(*t, string("Umowa").as_span(), {.chain = {.roots = roots}});
    println("{}", v->signatures[0].level == crypto::esig::level::b_t);
}
```

Output:

```text
true
```

## See also

- [extend](cades-extend.md)
- [sgcl::crypto::cades](cades.md)
