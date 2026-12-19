[sgcl](../README.md) › [crypto](README.md)

# sgcl::crypto::webauthn

```cpp
#include <sgcl/crypto/webauthn.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::webauthn {
    struct relying_party;
    struct user;
    struct creation_settings;
    enum class attestation_type : uint8_t;
    struct credential;
    struct registration_options;
    struct authentication;
    struct authentication_options;

    vector<byte> challenge();
    string creation_options(const relying_party& rp, const user& u, span<const byte> challenge,
                            const creation_settings& s = {});
    string request_options(const relying_party& rp, span<const byte> challenge,
                           const vector<vector<byte>>& allow = {},
                           string_view user_verification = "preferred");
    expected<credential, error> verify_registration(const relying_party& rp,
                                                    string_view response_json,
                                                    span<const byte> challenge,
                                                    const registration_options& o = {});
    expected<vector<byte>, error> credential_id(string_view response_json);
    expected<authentication, error> verify_authentication(const relying_party& rp,
                                                          string_view response_json,
                                                          span<const byte> challenge,
                                                          const credential& stored,
                                                          const authentication_options& o = {});
}
```

`sgcl::crypto::webauthn` is Web Authentication (W3C, Level 3) for the relying party: the passkeys of a site's users.
A registration: the site gives [creation_options](webauthn-creation_options.md) with a [challenge](webauthn-challenge.md),
the page passes them to `navigator.credentials.create()`, and the browser's answer, `PublicKeyCredential.toJSON()`,
comes back to [verify_registration](webauthn-verify_registration.md), which gives the [credential](webauthn-credential.md)
to store. A login: [request_options](webauthn-request_options.md), `navigator.credentials.get()`, and
[verify_authentication](webauthn-verify_authentication.md) against the stored credential. What is checked is the
specification's (§7.1, §7.2): the client data's type, challenge and origin, the hash of the RP ID, the user's presence
and verification, the backup flags, the counter, the signature by the credential's [COSE key](cose-key/README.md), and
the attestation statements of the formats none, packed, fido-u2f and apple.

**The implementation has not been through an independent cryptographic audit.**

## Rules

- **The challenge is the site's**: 32 random bytes kept with the session until the answer comes, used once.
- **The origins are the site's**: an answer from an origin not in `relying_party::origins`, or from a frame of
  another origin, is refused.
- **The attestation's trust is the program's**: a registration verifies the statement's signature and gives its
  certificates ([credential](webauthn-credential.md)`::certificates`); whether the chain leads to a root the site trusts
  (a vendor's, the FIDO metadata's) the program decides with [x509](x509.md). Most sites ask for none.
- **The counter**: a login whose counter is not above the stored one is refused unless the program allows it (a cloned
  authenticator, §6.1.1); passkeys synced between devices count 0, which passes.
- **JSON in, JSON out**: the options are the JSON forms of Level 3 (`parseCreationOptionsFromJSON`), the answers the
  browser's `toJSON()`, base64url throughout; the endpoints are the program's, a few lines of
  [net::http](../net/http/README.md).
- **Tested against an authenticator emulated in its tests**, no other relying-party library being on the machine it
  was written on; tpm, android-key and android-safetynet attestation are `errc::unsupported`.

## Member types

| Type | Definition |
|---|---|
| [webauthn::attestation_type](webauthn-attestation_type.md) | how a registration's attestation vouches for the authenticator |
| [webauthn::authentication](webauthn-authentication.md) | what a login establishes |
| [webauthn::authentication_options](webauthn-authentication_options.md) | what a login requires |
| [webauthn::creation_settings](webauthn-creation_settings.md) | what a registration asks of the browser |
| [webauthn::credential](webauthn-credential.md) | a registered credential, to store |
| [webauthn::registration_options](webauthn-registration_options.md) | what a registration requires |
| [webauthn::relying_party](webauthn-relying_party.md) | the site: its RP ID, name and origins |
| [webauthn::user](webauthn-user.md) | the account a credential is made for |

## Non-member functions

| Function | Description |
|---|---|
| [webauthn::challenge](webauthn-challenge.md) | a challenge of 32 random bytes |
| [webauthn::creation_options](webauthn-creation_options.md) | the options of a registration, as JSON for the page |
| [webauthn::credential_id](webauthn-credential_id.md) | the id of the credential a login's answer is of |
| [webauthn::request_options](webauthn-request_options.md) | the options of a login, as JSON for the page |
| [webauthn::verify_authentication](webauthn-verify_authentication.md) | a login's answer verified |
| [webauthn::verify_registration](webauthn-verify_registration.md) | a registration's answer verified, the credential to store |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::webauthn::relying_party rp{"example.com", "Example", {"https://example.com"}};
    crypto::webauthn::user alice{encoding::hex::decode("01020304").value(), "alice", "Alice"};
    auto challenge = encoding::hex::decode("00112233445566778899aabbccddeeff").value();
    string options = crypto::webauthn::creation_options(rp, alice, challenge);
    println("{}", options.starts_with("{\"rp\":{\"id\":\"example.com\""));
    // what came back from a page that was not the site's
    auto r = crypto::webauthn::verify_registration(rp, "{}", challenge);
    println("{}", r.error().message());
}
```

Output:

```text
true
webauthn: not a public-key credential with a rawId
```

## See also

- [cose](cose.md): the credentials' keys
- [x509](x509.md): an attestation's chain
- [The module](README.md)
