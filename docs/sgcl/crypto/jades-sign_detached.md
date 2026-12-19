[sgcl](../README.md) › [crypto](README.md) › [jades](jades.md)

# sgcl::crypto::jades::sign_detached, async_sign_detached

```cpp
expected<string, error> sign_detached(span<const byte> payload,                             // (1)
                                      const x509::certificate& signer,
                                      const x509::signing_key& key,
                                      const esig::sign_options& o = {});
async::task<expected<string, error>> async_sign_detached(vector<byte> payload,              // (2)
                                                         x509::certificate signer,
                                                         x509::signing_key key,
                                                         esig::sign_options o) noexcept;
```

The same as [sign](jades-sign.md), the payload left out of the serialization (RFC 7515 Appendix F): compact
`header..signature`, or the JSON without its `payload` member.

1. Waits on the calling thread for the time-stamps and the revocation data the level asks for.
2. The same as a task: the time-stamps and the revocation data awaited, the arguments owned. A key of the
   module's kinds is a view that must outlive the task; a token's key is held by the task, its handle copied.
   The errors as (1)'s; (1)'s exceptions end the task with them.

## Parameters

| Parameter | Description |
|---|---|
| `payload` | the data signed, not carried; (2) owned by the task |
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
    auto s = crypto::jades::sign_detached(string("payload").as_span(), signer, key);
    println("{}", crypto::jades::verify_detached(*s, string("payload").as_span(),
                                                 {.chain = {.roots = roots}})
                      .has_value());
}
```

Output:

```text
true
```

## See also

- [sign](jades-sign.md)
- [verify_detached](jades-verify_detached.md)
- [sgcl::crypto::jades](jades.md)
