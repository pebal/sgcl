[sgcl](../README.md) › [crypto](README.md) › [webauthn](webauthn.md)

# sgcl::crypto::webauthn::verify_authentication

```cpp
[[nodiscard]]
expected<authentication, error> verify_authentication(const relying_party& rp,
                                                      string_view response_json,
                                                      span<const byte> challenge,
                                                      const credential& stored,
                                                      const authentication_options& o = {});
```

A login (§7.2): the browser's `PublicKeyCredential.toJSON()` of `get()`, of the credential `stored`. Checked: the
credential id; the client data's type (`webauthn.get`), challenge and origin; the authenticator data's RP ID hash,
user presence (and verification when `o` requires it), backup eligibility unchanged; the signature over the
authenticator data and the client data's hash by the stored key; the counter grown.

## Parameters

| Parameter | Description |
|---|---|
| `rp` | the site |
| `response_json` | the browser's answer, its JSON text, read where it lies and not kept |
| `challenge` | the challenge given for it |
| `stored` | the credential stored at the registration |
| `o` | what is required |

## Return value

The [authentication](webauthn-authentication.md) (its new counter to store), or an [error](error/README.md):
[errc::malformed](errc.md) for an answer that cannot be read, [errc::verification](errc.md) for a check that fails.

## Complexity

Linear in the answer's size, and one signature verified.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::webauthn::relying_party rp{"example.com", "Example", {"https://example.com"}};
    // a login answer of another credential than the stored one
    crypto::webauthn::credential stored{encoding::hex::decode("0102").value(),
                                        crypto::cose::key(crypto::p256::private_key::generate().public_key())};
    auto r = crypto::webauthn::verify_authentication(rp, "{\"type\":\"public-key\",\"id\":\"AQID\",\"rawId\":\"AQID\"}",
                                                     crypto::webauthn::challenge(), stored);
    println("{}", r.error().message());
}
```

Output:

```text
webauthn: the answer is of another credential
```

## See also

- [authentication](webauthn-authentication.md): what it gives
- [request_options](webauthn-request_options.md): what came before
- [sgcl::crypto::webauthn](webauthn.md)
