[sgcl](../README.md) › [crypto](README.md) › [openpgp](openpgp.md)

# sgcl::crypto::openpgp::verification

```cpp
#include <sgcl/crypto/openpgp.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::openpgp {
    struct verification {
        bool valid = false;
        string signer;
        time::datetime created;
        string reason;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

One signature checked: by [verify](openpgp-verify.md) over data, by [verify_message](openpgp-verify_message.md) in a
signed message, by [decrypt](openpgp-decrypt.md) inside an encrypted one. A signature that does not verify is not an
error of the call: it is one of these, `valid` false, with the reason, so that a document of several signatures says
of each what it is.

## Member objects

| Member | Description |
|---|---|
| `valid` | whether the signature is a valid one of a key given, made while that key was valid; `false` by default |
| `signer` | the [fingerprint](openpgp-certificate/fingerprint.md) of the certificate whose key made it; empty when no key given matched |
| `created` | when the signature says it was made, in UTC; the epoch when it could not be read |
| `reason` | why it is not valid, empty when it is: `"no key"`, `"bad signature"`, `"expired key"`, `"expired signature"`, `"revoked key"`, `"a key not for signing"`, `"a hash too weak or unknown"`, `"not a signature of a document"`, `"not checked: …"` past a call's work limit, and the sentences of a signature that does not read |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto ada = crypto::openpgp::secret_key::generate({.user_ids = {"Ada <ada@example.org>"}});
    auto bob = crypto::openpgp::secret_key::generate({.user_ids = {"Bob <bob@example.org>"}});
    auto signature = crypto::openpgp::sign(string("release 1.4.2").as_span(), ada);

    for (const auto& v : crypto::openpgp::verify(string("release 1.4.2").as_span(), signature,
                                                 {bob.public_certificate()})) {
        println("{} '{}'", v.valid, v.reason);
    }
    for (const auto& v : crypto::openpgp::verify(string("release 1.4.3").as_span(), signature,
                                                 {ada.public_certificate()})) {
        println("{} '{}'", v.valid, v.reason);
    }
}
```

Output:

```text
false 'no key'
false 'bad signature'
```

## See also

- [verify](openpgp-verify.md), [verify_message](openpgp-verify_message.md): what gives them
- [sgcl::crypto::openpgp](openpgp.md)
