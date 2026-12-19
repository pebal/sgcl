[sgcl](../README.md) › [crypto](README.md) › [webauthn](webauthn.md)

# sgcl::crypto::webauthn::credential

```cpp
#include <sgcl/crypto/webauthn.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::webauthn {
    struct credential {
        vector<byte> id;
        cose::key public_key;
        uint32_t sign_count = 0;
        bool user_verified = false;
        bool backup_eligible = false;
        bool backed_up = false;
        array<byte, 16> aaguid{};
        string attestation_format;
        attestation_type attestation = attestation_type::none;
        vector<x509::certificate> certificates;
        vector<string> transports;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

A registered credential: what [verify_registration](webauthn-verify_registration.md) gives and the site stores
beside the account — the id, the key (as its [COSE bytes](cose-key/to_bytes.md)), the counter, the backup
eligibility — and what the attestation said, for the program's policy.

## Member objects

| Member | Description |
|---|---|
| `id` | the credential id: what logins name it by |
| `public_key` | its key |
| `sign_count` | the signature counter at the registration; each login's is stored in its place |
| `user_verified` | whether the user was verified at the registration (UV) |
| `backup_eligible` | whether the credential may be synced (BE): a passkey; it never changes |
| `backed_up` | whether it is synced now (BS) |
| `aaguid` | the authenticator model's id, zeros when not said |
| `attestation_format` | "none", "packed", "fido-u2f" or "apple" |
| `attestation` | how the attestation vouches, [attestation_type](webauthn-attestation_type.md) |
| `certificates` | the attestation's chain, the leaf first, for the program to verify against its roots |
| `transports` | the transports the browser reported: "internal", "hybrid", "usb", "nfc", "ble" |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::webauthn::credential c{encoding::hex::decode("0102").value(),
                                   crypto::cose::key(crypto::p256::private_key::generate().public_key())};
    println("{} {}", c.id.size(), c.sign_count);
}
```

Output:

```text
2 0
```

## See also

- [webauthn::verify_registration](webauthn-verify_registration.md)
- [sgcl::crypto::webauthn](webauthn.md)
