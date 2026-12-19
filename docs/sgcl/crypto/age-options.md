[sgcl](../README.md) › [crypto](README.md) › [age](age.md)

# sgcl::crypto::age::options

```cpp
#include <sgcl/crypto/age.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::age {
    struct options {
        bool armor = false;
        int work_factor = 18;
    };
}
```

What the one-shot [encrypt](age-encrypt.md) and [encrypt_with_passphrase](age-encrypt_with_passphrase.md) do beside
the recipients: the ASCII armor, and the work factor of a passphrase's scrypt.

## Member objects

| Member | Description |
|---|---|
| `armor` | the file as ASCII armor (`-----BEGIN AGE ENCRYPTED FILE-----`, base64 in lines of 64), for mail, YAML, a terminal; `false` by default |
| `work_factor` | a passphrase's scrypt: N = 2^work_factor, 1 to 30; 18 by default, age's (256 MiB) |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto file = crypto::age::encrypt_with_passphrase(string("x").as_span(),
                                                     crypto::secret_text("pass").as_span(),
                                                     {.armor = true, .work_factor = 10});
    println("{}", string(file).starts_with("-----BEGIN AGE ENCRYPTED FILE-----"));
}
```

Output:

```text
true
```

## See also

- [age::encrypt](age-encrypt.md), [age::encrypt_with_passphrase](age-encrypt_with_passphrase.md): what takes it
- [sgcl::crypto::age](age.md)
