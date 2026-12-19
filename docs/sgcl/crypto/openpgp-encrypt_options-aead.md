[sgcl](../README.md) › [crypto](README.md) › [openpgp](openpgp.md) › [encrypt_options](openpgp-encrypt_options.md)

# sgcl::crypto::openpgp::encrypt_options::aead

```cpp
#include <sgcl/crypto/openpgp.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::openpgp {
    struct encrypt_options {
        enum class aead : uint8_t { ocb, gcm };
    };
}
```

The AEAD of the SEIPD v2 packet a message is encrypted into (RFC 9580 §5.13.2), each chunk of 64 KiB sealed under
AES-256.

| Value | Description |
|---|---|
| `ocb` | [AES-OCB](aes_ocb/README.md), which RFC 9580 requires of every implementation; the default |
| `gcm` | [AES-GCM](aes_gcm/README.md), for a reader that has no OCB (a FIPS module) |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto key = crypto::openpgp::secret_key::generate({.user_ids = {"Ada <ada@example.org>"}});
    vector<crypto::openpgp::certificate> to = {key.public_certificate()};
    vector<crypto::openpgp::secret_key> keys;
    keys.push_back(key.clone());

    using aead = crypto::openpgp::encrypt_options::aead;
    for (aead mode : {aead::ocb, aead::gcm}) {
        auto message =
            crypto::openpgp::encrypt(string("in either mode").as_span(), to, {.mode = mode});
        println("{}", string(crypto::openpgp::decrypt(*message, keys)->data.as_span()));
    }
}
```

Output:

```text
in either mode
in either mode
```

## See also

- [encrypt_options](openpgp-encrypt_options.md)
- [sgcl::crypto::openpgp](openpgp.md)
