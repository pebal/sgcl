[sgcl](../README.md) › [crypto](README.md) › [age](age.md)

# sgcl::crypto::age::decrypt_with_passphrase

```cpp
[[nodiscard]] expected<vector<byte>, error> decrypt_with_passphrase(span<const byte> file,
                                                                  span<const byte> passphrase,
                                                                  int max_work_factor = 18);
```

The plaintext of `file`, binary or armored, encrypted under `passphrase`. The work factor the file names is refused
when it is above `max_work_factor`, before any work: a file could otherwise ask for terabytes of memory. The default,
18 (256 MiB of memory, about 0.7 s), is what [encrypt_with_passphrase](age-encrypt_with_passphrase.md) writes by
default, the module's cap on a derivation that comes with data; a program raises it for files it trusts that were
made with more. When a chunk's tag does not match, the chunks opened before it are zeroed with the result, which is let go of,
as [decrypt](age-decrypt.md)'s are.

## Parameters

| Parameter | Description |
|---|---|
| `file` | the file's bytes, binary or armored |
| `passphrase` | the passphrase, bytes (a text through `as_span()`) |
| `max_work_factor` | the most work accepted: N = 2^max_work_factor, 18 (256 MiB) by default |

## Return value

The plaintext, or an [error](error/README.md): [errc::authentication](errc.md) for a wrong passphrase or a damaged file,
[errc::unsupported](errc.md) for a work factor past the maximum, naming `max_work_factor`, [errc::malformed](errc.md)
for a header that cannot be read, a header past a mebibyte, or an scrypt stanza beside others.

## Complexity

scrypt's of the file's work factor, then linear in `file.size()`.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto file = crypto::age::encrypt_with_passphrase(string("x").as_span(),
                                                     crypto::secret_text("pass").as_span(),
                                                     {.work_factor = 12});
    println("{}",
            crypto::age::decrypt_with_passphrase(file, crypto::secret_text("pass").as_span(), 10)
                .error()
                .message());
    println("{}",
            string(crypto::age::decrypt_with_passphrase(file, crypto::secret_text("pass").as_span())
                       .value()));
}
```

Output:

```text
age: an scrypt work factor of 12, past the most allowed, 10 (max_work_factor)
x
```

## See also

- [encrypt_with_passphrase](age-encrypt_with_passphrase.md): the other way
- [sgcl::crypto::age](age.md)
