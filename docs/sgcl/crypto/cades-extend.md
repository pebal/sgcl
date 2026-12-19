[sgcl](../README.md) › [crypto](README.md) › [cades](cades.md)

# sgcl::crypto::cades::extend

```cpp
expected<vector<byte>, error> extend(span<const byte> signature, const esig::sign_options& o);    // (1)
expected<vector<byte>, error> extend(const req::declares<family::bytes> auto& signature,          // (2)
                                     const esig::sign_options& o);
template<class B, class E> requires req::declares<B, family::bytes>
expected<vector<byte>, error> extend(const expected<B, E>& signature,                             // (3)
                                     const esig::sign_options& o);
```

The signature raised to `o.level`, each of its SignerInfos: what is missing added — the signature time-stamp, the
validation data, an archive time-stamp. At `b_lta` again: a renewal, one more archive time-stamp over all of it
(before the last one's TSA certificate expires or its algorithms weaken). A level below the signature's own changes
nothing. A detached signature raised to `b_lta` needs its content: [extend_detached](cades-extend_detached.md).

1. The signature as a `span` of bytes (a `std::vector<byte>`, a buffer of the program's): copied once, at the call,
   into a managed buffer of its length, since what the parse reads are views of the bytes.
2. The signature as an object of the [bytes](../core/family/bytes.md) family, which keeps its bytes with their owner
   (a `vector<byte>`, a `string`, a `slice<const byte>`): read where it lies, no copy.
3. An [expected](../core/expected/README.md) of such an object, passed whole (`extend(io::read_file(p), o)`), taken
   as its value: read as the object of (2) is, with no `*` at the call; without a value, `bad_expected_access<E>`
   with the error's message.

## How it works

Nothing of the signature is verified: each SignerInfo (at most 64, as [verify](cades-verify.md) takes them) gets
what the level asks and it lacks. A signature of more SignerInfos, or B-LTA asked of a hash other than SHA-256,
SHA-384 or SHA-512, is refused before any work. B-T awaits the stamper for a time-stamp over the signature value, of
the SignerInfo's own digest algorithm. B-LT reads the SignedData's certificates once for all SignerInfos and looks
each signer up by its sid; it gathers the validation data of the signer's certificates and of its time-stamps' TSAs
(`o.validation`, then what `o.revocation` fetches for each of them when it is set, handed the signer with the
options' and the SignedData's certificates) and adds the certificates, CRLs and OCSP responses the SignedData does
not hold yet, each looked up by its bytes in sets kept for all SignerInfos. B-LTA
digests the content and hashes the SignedData's certificates and CRLs once for all SignerInfos; each SignerInfo then
adds only the hashes of its unsigned attributes to its ats-hash-index-v3 and awaits the stamper for an archive
time-stamp over the content's digest, its fields and that index.

## Parameters

| Parameter | Description |
|---|---|
| `signature` | a CAdES signature, DER or BER |
| `o` | the [level](esig-level.md) raised to, the stamper, the validation data, the certificates beyond the signature's |

## Return value

The DER of the raised signature, or the error: `errc::malformed` for bytes that do not read and for a detached signature raised to `b_lta` (its content is given to [extend_detached](cades-extend_detached.md)); `errc::unsupported` for more than 64 SignerInfos, for a time-stamp of a hash other than SHA-256, SHA-384 or SHA-512 (`o.hash` at `b_lta`, SHA-1 taken as SHA-256; a SignerInfo's own digest algorithm at `b_t`, so a SHA-1 or SHA-224 SignerInfo is not raised to B-T); `errc::verification` at `b_lt` for a signer's certificate neither in the SignedData nor in `o.certificates`; the stamper's or the revocation source's error.

## Complexity

Linear in the signature's size: at most 64 SignerInfos; B-T a time-stamp for each SignerInfo that lacks one; B-LT the SignedData's certificates read once for all SignerInfos, each SignerInfo's signer looked up by its sid, the chains' data gathered per SignerInfo (`o.revocation` called for each chain), certificates and revocation data added once each; B-LTA the content's digest and the certificates' and CRLs' hashes made once for all SignerInfos, then per SignerInfo its unsigned attributes' hashes, its fields and one archive time-stamp.

## Exceptions

- (1–3) `std::invalid_argument` for a level of `b_t` or above without `o.timestamps`, a precondition of the options;
  nothing the signature holds throws.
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
    auto s = crypto::cades::sign(string("Umowa").as_span(), signer, key);
    auto t = crypto::cades::extend(*s, {.level = crypto::esig::level::b_t, .timestamps = stamper});
    auto v = crypto::cades::verify(*t, {.chain = {.roots = roots}});
    println("{}", v->signatures[0].level == crypto::esig::level::b_t);
}
```

Output:

```text
true
```

## See also

- [extend_detached](cades-extend_detached.md), [async_extend](cades-async_extend.md)
- [sgcl::crypto::cades](cades.md)
