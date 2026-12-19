[sgcl](../README.md) › [crypto](README.md) › [openpgp](openpgp.md) › [sign_options](openpgp-sign_options.md)

# sgcl::crypto::openpgp::sign_options::form

```cpp
#include <sgcl/crypto/openpgp.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::openpgp {
    struct sign_options {
        enum class form : uint8_t { detached, inline_, cleartext };
    };
}
```

The form of what [sign](openpgp-sign.md) makes.

| Value | Description |
|---|---|
| `detached` | a signature alone, beside the data it covers (a release's `.sig`, `.asc`), checked by [verify](openpgp-verify.md); the default |
| `inline_` | a signed message: a one-pass signature, the data in a literal data packet, the signature; read by [verify_message](openpgp-verify_message.md) |
| `cleartext` | the cleartext signature framework (RFC 9580 §7): the text readable as it is, dash-escaped, then the signature over its canonical form; read by [verify_message](openpgp-verify_message.md) |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto key = crypto::openpgp::secret_key::generate({.user_ids = {"Ada <ada@example.org>"}});
    auto text = crypto::openpgp::sign(string("- tofu\n- noodles\n").as_span(), key,
                                      {.as = crypto::openpgp::sign_options::form::cleartext});
    string s(text.as_slice());
    print("{}", s.substr(0, s.find("-----BEGIN PGP SIGNATURE-----")));
}
```

Output:

```text
-----BEGIN PGP SIGNED MESSAGE-----

- - tofu
- - noodles
```

## See also

- [sign_options](openpgp-sign_options.md)
- [sgcl::crypto::openpgp](openpgp.md)
