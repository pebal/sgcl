[sgcl](../README.md) › [crypto](README.md) › [jades](jades.md)

# sgcl::crypto::jades::extend

```cpp
expected<string, error> extend(const string& signature, const esig::sign_options& o);
```

The signature raised to `o.level`: the etsiU elements missing added (sigTst, anyValData, arcTst; at `b_lta`
again a renewal), the serialization flattened JSON from B-T. A level below the signature's own changes nothing. A
general serialization of several signatures is raised one signature at a time (`errc::unsupported`); a detached
signature raised to `b_lta` needs its payload: [extend_detached](jades-extend_detached.md).

## How it works

Nothing of the signature is verified: what the level asks and the signature lacks is appended to etsiU. A general
serialization of more than one signature is refused (`errc::unsupported`) before any of its signatures is read, and
a detached signature raised to `b_lta` without its payload before the stamper is asked. The payload is kept as read,
not copied. B-T awaits the stamper for a sigTst over the signature, unless one is there; a time-stamp is of `o.hash`,
refused before the stamper is asked when it is not SHA-256, SHA-384 or SHA-512. B-LT gathers the validation data of
the signer's certificates (x5c and the options') and of its time-stamps' TSAs (`o.validation`, then what
`o.revocation` fetches for each of them when it is set) and adds an anyValData with the certificates, CRLs and OCSP
responses the signature does not hold yet, each looked up by its bytes, not scanned for: the certificates (the
signer's chain, those the signature's sigTst and arcTst tokens carry, the gathered ones), the CRLs and the OCSP
responses each made into their array in one step. B-LTA awaits the stamper for an arcTst over the payload, the
protected header, the signature and every etsiU element before it, an input hashed in parts, never built. An etsiU
in clear JSON is raised to B-T or above only in its base64url form (`errc::unsupported`).

The raised signature is written once: its etsiU elements, those read kept as read and those added, are made into the
etsiU array in one step, each element costing its own bytes in time and memory and none copied for another; the
flattened JSON (payload, protected header, etsiU, signature) is then written once.

## Parameters

| Parameter | Description |
|---|---|
| `signature` | a JAdES signature, compact or flattened |
| `o` | the [level](esig-level.md) raised to, the stamper, the validation data, the certificates beyond the signature's |

## Return value

The raised serialization, or the error: `errc::malformed` for a serialization that does not read (a general one of no signatures among it) and for a detached signature raised to `b_lta` (its payload is given to [extend_detached](jades-extend_detached.md)); `errc::unsupported` for a general serialization of several signatures (more than 64 among them), for an etsiU in clear JSON at `b_t` or above, and for a time-stamp of `o.hash` other than SHA-256, SHA-384 or SHA-512 (SHA-1 taken as SHA-256); the signer's certificate's error at `b_lt`; the stamper's or the revocation source's error.

## Complexity

Linear in the signature's size: each etsiU element read in a fixed number of passes and written once, costing its own bytes in time and memory; the payload hashed once, at B-LTA; nothing copied per part. A time-stamp for each level added, and the revocation source called for each chain.

## Exceptions

`std::invalid_argument` for a level of `b_t` or above without `o.timestamps`, a precondition of the options; nothing the signature holds throws.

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
    auto s = crypto::jades::sign(string("payload").as_span(), signer, key);
    auto t = crypto::jades::extend(*s, {.level = crypto::esig::level::b_t, .timestamps = stamper});
    auto v = crypto::jades::verify(*t, {.chain = {.roots = roots}});
    println("{}", v->signatures[0].level == crypto::esig::level::b_t);
}
```

Output:

```text
true
```

## See also

- [extend_detached](jades-extend_detached.md), [async_extend](jades-async_extend.md)
- [sgcl::crypto::jades](jades.md)
