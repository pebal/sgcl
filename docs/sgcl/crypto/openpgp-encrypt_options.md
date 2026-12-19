[sgcl](../README.md) › [crypto](README.md) › [openpgp](openpgp.md)

# sgcl::crypto::openpgp::encrypt_options

```cpp
#include <sgcl/crypto/openpgp.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::openpgp {
    struct encrypt_options {
        bool armor = true;
        enum class aead : uint8_t { ocb, gcm } mode = aead::ocb;
        string file_name;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

What a message made by [encrypt](openpgp-encrypt.md), [encrypt_with_password](openpgp-encrypt_with_password.md) or
[encrypt_stream](openpgp-encrypt_stream.md) is beside its data: armored or binary, its AEAD, and the name in its
literal data packet. The cipher is AES-256 in every case.

## Member types

| Type | Definition |
|---|---|
| [aead](openpgp-encrypt_options-aead.md) | the AEAD of SEIPD v2: OCB or GCM |

## Member objects

| Member | Description |
|---|---|
| `armor` | the message as ASCII armor, `-----BEGIN PGP MESSAGE-----`; `true` by default, `false` for binary |
| `mode` | the [aead](openpgp-encrypt_options-aead.md); `aead::ocb` by default |
| `file_name` | the name in the literal data packet, what a reader's [decrypted](openpgp-decrypted.md)`::file_name` gives; empty by default, so that no name leaks |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto key = crypto::openpgp::secret_key::generate({.user_ids = {"Ada <ada@example.org>"}});
    vector<crypto::openpgp::certificate> to = {key.public_certificate()};
    crypto::openpgp::encrypt_options binary{.armor = false, .file_name = "report.txt"};
    auto message = crypto::openpgp::encrypt(string("report").as_span(), to, binary);
    println("{}", message->as_slice().subslice(0, 1)[0] == byte(0xc1));

    vector<crypto::openpgp::secret_key> keys;
    keys.push_back(key.clone());
    println("{}", crypto::openpgp::decrypt(*message, keys)->file_name);
}
```

Output:

```text
true
report.txt
```

## See also

- [encrypt](openpgp-encrypt.md): what takes it
- [sgcl::crypto::openpgp](openpgp.md)
