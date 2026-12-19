[sgcl](../README.md) › [crypto](README.md) › [esig](esig.md)

# sgcl::crypto::esig::sign_options

```cpp
#include <sgcl/crypto/esig.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::esig {
    struct sign_options {
        esig::level level = level::b_b;
        tsp::stamper timestamps;
        esig::revocation_source revocation;
        validation_data validation;
        x509::chain certificates;
        optional<time::datetime> signing_time;
        hash_id hash = hash_id::sha256;
        esig::commitment commitment = commitment::none;
        vector<string> roles;
        optional<esig::place> place;
        optional<esig::policy> policy;
        string content_type;
        string id;
        string insert_after;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::crypto::esig::sign_options` is how a CAdES, XAdES or JAdES signature is made, and to what level `extend`
raises one. The same fields for the three formats; the two of XAdES's enveloped signature last.

## Member objects

| Member | Description |
|---|---|
| `level` | the [level](esig-level.md): B-B by default |
| `timestamps` | from `b_t`: what gets the time-stamps, a [tsp::stamper](tsp-stamper.md) (a TSA in the program, one over HTTP) |
| `revocation` | from `b_lt`: what fetches OCSP responses and CRLs ([revocation_source](esig-revocation_source.md)); none: only `validation` |
| `validation` | from `b_lt`: the [validation data](esig-validation_data.md) the program holds already, used before fetching |
| `certificates` | the signer's intermediates and root: carried with the signature, B-LT's whole chain |
| `signing_time` | the claimed signing time; nullopt: now |
| `hash` | the digests of the data and of the certificates; SHA-1 is taken as SHA-256 (CAdES with Ed25519: SHA-512) |
| `commitment` | a [commitment](esig-commitment.md) type |
| `roles` | the roles the signer claims |
| `place` | where it was signed ([place](esig-place.md)) |
| `policy` | a signature [policy](esig-policy.md) |
| `content_type` | the data's MIME type: CAdES mime-type, XAdES DataObjectFormat (`text/xml` and `application/octet-stream` when empty), JAdES `cty`; empty: none written |
| `id` | XAdES enveloped: the document element's ID, the Reference `URI="#id"`; empty: `URI=""`, the whole document |
| `insert_after` | XAdES enveloped: the local name of the document element's child the Signature goes after; empty: its last child |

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
    auto s = crypto::cades::sign(string("Umowa").as_span(), signer, key,
                                  {.level = crypto::esig::level::b_t,
                                   .timestamps = stamper,
                                   .certificates = {ca},
                                   .roles = {"Prezes Zarządu"},
                                   .content_type = "text/plain"});
    auto v = crypto::cades::verify(*s, {.chain = {.roots = roots}});
    println("{}", v->signatures[0].roles[0]);
}
```

Output:

```text
Prezes Zarządu
```

## See also

- [verify_options](esig-verify_options.md)
- [sgcl::crypto::esig](esig.md)
