[sgcl](../README.md) › [crypto](README.md) › [webauthn](webauthn.md)

# sgcl::crypto::webauthn::verify_registration

```cpp
[[nodiscard]] expected<credential, error> verify_registration(const relying_party& rp,
                                                              string_view response_json,
                                                              span<const byte> challenge,
                                                              const registration_options& o = {});
```

A registration (§7.1): the browser's `PublicKeyCredential.toJSON()` of `create()`. Checked: the client data's type
(`webauthn.create`), challenge and origin; the attestation object's authenticator data — the RP ID's hash, the user's
presence (and verification when `o` requires it), the backup flags, the attested credential data, the credential's
algorithm one of `o.algorithms`; the credential id the answer's; the attestation statement of its format (none, packed
self or with x5c, fido-u2f, apple).

## Parameters

| Parameter | Description |
|---|---|
| `rp` | the site |
| `response_json` | the browser's answer, its JSON text, read where it lies and not kept |
| `challenge` | the challenge given for it |
| `o` | what is required |

## Return value

The [credential](webauthn-credential.md) to store, or an [error](error/README.md): [errc::malformed](errc.md) for an
answer that cannot be read, [errc::verification](errc.md) for a check that fails (the message names it),
[errc::unsupported](errc.md) for an attestation format or a key the module does not verify.

## Complexity

Linear in the answer's size, and a signature or two verified.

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
    auto r = crypto::webauthn::verify_registration(rp, "{\"type\":\"public-key\",\"id\":\"AA\",\"rawId\":\"AA\",\"response\":{}}",
                                                   crypto::webauthn::challenge());
    println("{}", r.error().message());
}
```

Output:

```text
webauthn: clientDataJSON is not JSON
```

## See also

- [credential](webauthn-credential.md): what it gives
- [creation_options](webauthn-creation_options.md): what came before
- [sgcl::crypto::webauthn](webauthn.md)
