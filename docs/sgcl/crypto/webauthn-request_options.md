[sgcl](../README.md) › [crypto](README.md) › [webauthn](webauthn.md)

# sgcl::crypto::webauthn::request_options

```cpp
string request_options(const relying_party& rp, span<const byte> challenge,
                       const vector<vector<byte>>& allow = {},
                       string_view user_verification = "preferred");
```

The PublicKeyCredentialRequestOptionsJSON of a login: the challenge, the RP ID, the credentials allowed (the ids of the
account's, or none for a passkey the user picks) and the user verification. For
`PublicKeyCredential.parseRequestOptionsFromJSON()` and `navigator.credentials.get({publicKey})`.

## Parameters

| Parameter | Description |
|---|---|
| `rp` | the site |
| `challenge` | the ceremony's challenge |
| `allow` | the ids of the credentials allowed; none by default |
| `user_verification` | "required", "preferred" or "discouraged" |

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
    println("{}", crypto::webauthn::request_options(rp, encoding::hex::decode("0001").value()));
}
```

Output:

```text
{"challenge":"AAE","timeout":300000,"rpId":"example.com","allowCredentials":[],"userVerification":"preferred"}
```

## See also

- [verify_authentication](webauthn-verify_authentication.md): the answer
- [sgcl::crypto::webauthn](webauthn.md)
