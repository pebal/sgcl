[sgcl](../README.md) › [crypto](README.md) › [openpgp](openpgp.md)

# sgcl::crypto::openpgp::decrypted

```cpp
#include <sgcl/crypto/openpgp.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::openpgp {
    struct decrypted {
        secret_bytes data;
        vector<verification> signatures;
        string file_name;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

What [decrypt](openpgp-decrypt.md) and [decrypt_with_password](openpgp-decrypt_with_password.md) give: the plaintext, a
[secret_bytes](secret_bytes/README.md) zeroed when it goes — up to 64 bytes inline in the value, where the program keeps
it, a longer one in plain memory of its own; the signatures of a message signed inside its encryption, each checked
against the certificates given; and the name in the literal data packet.

## Member objects

| Member | Description |
|---|---|
| `data` | the plaintext, a [secret_bytes](secret_bytes/README.md) |
| `signatures` | one [verification](openpgp-verification.md) per signature inside; none for a message not signed |
| `file_name` | the literal data packet's name, as the sender wrote it (not a path to trust); empty when none |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto ada = crypto::openpgp::secret_key::generate({.user_ids = {"Ada <ada@example.org>"}});
    auto bob = crypto::openpgp::secret_key::generate({.user_ids = {"Bob <bob@example.org>"}});
    vector<crypto::openpgp::certificate> to = {bob.public_certificate()};
    auto message = crypto::openpgp::encrypt(string("signed and sealed").as_span(), to, ada,
                                            {.file_name = "note.txt"});

    vector<crypto::openpgp::secret_key> keys;
    keys.push_back(bob.clone());
    auto d = crypto::openpgp::decrypt(*message, keys, {ada.public_certificate()});
    println("{} | {} | {}", string(d->data.as_span()), d->file_name, d->signatures[0].valid);
}
```

Output:

```text
signed and sealed | note.txt | true
```

## See also

- [decrypt](openpgp-decrypt.md): what gives it
- [sgcl::crypto::openpgp](openpgp.md)
