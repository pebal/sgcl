[sgcl](../README.md) › [crypto](README.md) › [openpgp](openpgp.md)

# sgcl::crypto::openpgp::verified

```cpp
#include <sgcl/crypto/openpgp.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::openpgp {
    struct verified {
        vector<byte> data;
        vector<verification> signatures;
        string file_name;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

What [verify_message](openpgp-verify_message.md) gives of a signed message: exactly the bytes its signatures cover,
and one [verification](openpgp-verification.md) per signature found. Of an inline-signed message the data is its
literal data; of a cleartext-signed one, the text as it is signed — the dash-escapes undone, spaces and tabs at line
ends dropped, the lines joined by CRLF, no final line end — so that what is read is what was checked.

## Member objects

| Member | Description |
|---|---|
| `data` | the signed bytes |
| `signatures` | one [verification](openpgp-verification.md) per signature found |
| `file_name` | an inline message's literal data packet's name; empty for a cleartext message or when none |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto key = crypto::openpgp::secret_key::generate({.user_ids = {"Ada <ada@example.org>"}});
    auto message = crypto::openpgp::sign(string("line one  \nline two\n").as_span(), key,
                                         {.as = crypto::openpgp::sign_options::form::cleartext});
    auto v = crypto::openpgp::verify_message(message, {key.public_certificate()});
    // the signed bytes: the spaces at the first line's end dropped, CRLF, no final line end
    println("{}", encoding::hex::encode(v->data));
    println("{}", v->signatures[0].valid);
}
```

Output:

```text
6c696e65206f6e650d0a6c696e652074776f
true
```

## See also

- [verify_message](openpgp-verify_message.md): what gives it
- [sgcl::crypto::openpgp](openpgp.md)
