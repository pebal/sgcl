[sgcl](../README.md) › [crypto](README.md) › [openpgp](openpgp.md)

# sgcl::crypto::openpgp::sign_options

```cpp
#include <sgcl/crypto/openpgp.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::openpgp {
    struct sign_options {
        enum class form : uint8_t { detached, inline_, cleartext } as = form::detached;
        bool armor = true;
    };
}
```

What [sign](openpgp-sign.md) makes: a detached signature, an inline-signed message or a cleartext-signed one, armored
or binary.

## Member types

| Type | Definition |
|---|---|
| [form](openpgp-sign_options-form.md) | the form of what is made |

## Member objects

| Member | Description |
|---|---|
| `as` | the [form](openpgp-sign_options-form.md); `form::detached` by default |
| `armor` | armored (`PGP SIGNATURE`, `PGP MESSAGE`) or binary; `true` by default; the cleartext form is always armored |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto key = crypto::openpgp::secret_key::generate({.user_ids = {"Ada <ada@example.org>"}});
    auto binary = crypto::openpgp::sign(string("data").as_span(), key, {.armor = false});
    println("{}", binary[0] == byte(0xc2));
}
```

Output:

```text
true
```

## See also

- [sign](openpgp-sign.md): what takes it
- [sgcl::crypto::openpgp](openpgp.md)
