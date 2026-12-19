[sgcl](../README.md) › [crypto](README.md) › [jades](jades.md)

# sgcl::crypto::jades::sign, async_sign

```cpp
expected<string, error> sign(span<const byte> payload,                             // (1)
                             const x509::certificate& signer,
                             const x509::signing_key& key,
                             const esig::sign_options& o = {});
async::task<expected<string, error>> async_sign(vector<byte> payload,              // (2)
                                                x509::certificate signer,
                                                x509::signing_key key,
                                                esig::sign_options o) noexcept;
```

A JAdES signature of the payload at `o.level`: a JWS whose protected header holds `alg` (by the key: ES256, ES384,
ES512, EdDSA, RS256), `x5t#S256` and `x5c` (the signer and `o.certificates`), `iat` (the claimed time: TS 119 182-1
v1.2.1 prohibits `sigT` in new signatures since 2025-07-15), `cty`, and the JAdES parameters the options ask for:
`srCms`, `sigPl`, `srAts`, `sigPId`. B-B is the JWS Compact Serialization; from B-T the flattened JSON
serialization, its unprotected header's `etsiU` array holding `sigTst`, `anyValData` and `arcTst`, each element
base64url-encoded.

1. Waits on the calling thread for the time-stamps and the revocation data the level asks for.
2. The same as a task: the time-stamps and the revocation data awaited, the arguments owned. A key of the
   module's kinds is a view that must outlive the task; a token's key is held by the task, its handle copied.
   The errors as (1)'s; (1)'s exceptions end the task with them.

## How it works

The header written as compact JSON and base64url-encoded, the JWS Signing Input `header.payload` signed once by
the key (ECDSA's DER signature as r ‖ s, RFC 7518 §3.4). B-T's sigTst stamps the ASCII of the base64url signature
value; B-LTA's arcTst stamps payload, header and signature, base64url and dot-separated, followed by the etsiU
elements before it as they are written (TS 119 182-1 §5.3.6.2: the base64url incorporation, no canonicalization).

## Parameters

| Parameter | Description |
|---|---|
| `payload` | the data signed; (2) owned by the task |
| `signer` | the signer's certificate: its key is `key`'s |
| `key` | its private key, of any kind [x509::signing_key](x509-signing_key/README.md) takes but Ed448 (a key in a file, a PKCS #12 file's, a token's): one of the module's kinds must outlive the call (1) or the task (2), a token's is held by the task |
| `o` | the [level](esig-level.md), the stamper, the validation data, the properties ([sign_options](esig-sign_options.md)) |

## Return value

- (1) The serialization, or the error: a key that does not sign (a token's failure, a removed device or a closed
  session, with the token's code and message; [errc::closed](errc.md) for the key of a closed PKCS #12 file,
  [pkcs12::close](pkcs12/close.md)), the stamper's or the revocation source's. A closed file's key is answered
  before the certificate, the key and the level are checked: with a certificate of another key it is `errc::closed`, not
  `std::invalid_argument`.
- (2) A task of what (1) returns.

## Complexity

Linear in the payload's size, one signature, and a time-stamp per level from B-T. (2) the same.

## Exceptions

- (1) `std::invalid_argument` for a certificate whose key is not `key`, an Ed448 `key` (not written in this format), a level of `b_t` or above without `o.timestamps`.
- (2) None of its own: a task.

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
    auto s = crypto::jades::sign(string(R"({"invoice":"7/2026"})").as_span(), signer, key);
    auto v = crypto::jades::verify(*s, {.chain = {.roots = roots}});
    println("{} {}", v->header["alg"].as_string(), v->payload.size());
}
```

Output:

```text
ES256 20
```

## See also

- [sign_detached](jades-sign_detached.md)
- [verify](jades-verify.md)
- [sgcl::crypto::jades](jades.md)
