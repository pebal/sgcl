[sgcl](../README.md) › [crypto](README.md) › [age](age.md)

# sgcl::crypto::age::encrypt_with_passphrase

```cpp
vector<byte> encrypt_with_passphrase(span<const byte> plaintext, span<const byte> passphrase,
                                     const options& o = {});
```

`plaintext` encrypted under `passphrase`: the file key wrapped under scrypt of the passphrase and a random salt
(N = 2^`o.work_factor`, r = 8, p = 1), in a header of that stanza alone. With `o.armor` the ASCII armor.

## Parameters

| Parameter | Description |
|---|---|
| `plaintext` | the data, bytes (a text through `as_span()`) |
| `passphrase` | the passphrase, bytes (a text through `as_span()`) (the `bytes()` of a `secret_text` of [read_password](read_password.md)) |
| `o` | the armor and the work factor, 1 to 30 |

## Return value

The file's bytes.

## Complexity

scrypt's: 2^work_factor blocks of 1 KiB of memory and the time to fill them twice; then linear in `plaintext.size()`.

## Exceptions

`invalid_argument` when `o.work_factor` is outside 1..30.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // a low work factor for the example; 18, the default, takes about a second
    auto file = crypto::age::encrypt_with_passphrase(
        string("the plan").as_span(), crypto::secret_text("correct horse battery staple").as_span(),
        {.work_factor = 10});
    println("{}", string(crypto::age::decrypt_with_passphrase(
                             file, crypto::secret_text("correct horse battery staple").as_span())
                             .value()));
    println("{}", crypto::age::decrypt_with_passphrase(file, crypto::secret_text("wrong").as_span())
                      .error()
                      .message());
}
```

Output:

```text
the plan
age: no identity matched any of the file's recipients
```

## See also

- [decrypt_with_passphrase](age-decrypt_with_passphrase.md): the other way
- [scrypt](scrypt/README.md): the key derivation
- [sgcl::crypto::age](age.md)
