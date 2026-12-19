[sgcl](../README.md) › [crypto](README.md) › [webauthn](webauthn.md)

# sgcl::crypto::webauthn::creation_options

```cpp
string creation_options(const relying_party& rp, const user& u, span<const byte> challenge,
                        const creation_settings& s = {});
```

The PublicKeyCredentialCreationOptionsJSON of a registration (§5.4, §5.1.7): the relying party, the user (its id in
base64url), the challenge, the algorithms of `s` in its order, the timeout, the credentials to exclude, the
authenticator selection (resident key, user verification) and the attestation. The page gives it to
`PublicKeyCredential.parseCreationOptionsFromJSON()` and the result to `navigator.credentials.create({publicKey})`.

## Parameters

| Parameter | Description |
|---|---|
| `rp` | the site |
| `u` | the account |
| `challenge` | the ceremony's challenge |
| `s` | what is asked of the browser |

## Return value

The JSON text.

## Complexity

Linear in the sizes.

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
    crypto::webauthn::user u{encoding::hex::decode("2a").value(), "bob", "Bob"};
    println("{}", crypto::webauthn::creation_options(rp, u, encoding::hex::decode("0001").value(), {.algorithms = {crypto::cose::algorithm::es256}}));
}
```

Output:

```text
{"rp":{"id":"example.com","name":"Example"},"user":{"id":"Kg","name":"bob","displayName":"Bob"},"challenge":"AAE","pubKeyCredParams":[{"type":"public-key","alg":-7}],"timeout":300000,"excludeCredentials":[],"authenticatorSelection":{"residentKey":"required","requireResidentKey":true,"userVerification":"preferred"},"attestation":"none"}
```

## See also

- [verify_registration](webauthn-verify_registration.md): the answer
- [sgcl::crypto::webauthn](webauthn.md)
