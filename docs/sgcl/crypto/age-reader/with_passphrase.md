[sgcl](../../README.md) › [crypto](../README.md) › [age](../age.md) › [reader](README.md)

# sgcl::crypto::age::reader::with_passphrase

```cpp
static reader with_passphrase(const io::reader& in, span<const byte> passphrase,
                              int max_work_factor = 18);
```

A reader of the file on `in` under `passphrase`, which is copied into a `secret_bytes` of the reader's state and let
go of, zeroed, as soon as the header is read, or at the failure before it; nothing is read until the first read, and
scrypt runs there. A work factor in the file past `max_work_factor` fails the first read with
[errc::unsupported](../errc.md), naming `max_work_factor`, before scrypt runs. The default, 18 (256 MiB of memory), is
what the [writer](../age-writer/README.md) makes by default and the module's cap on a derivation that comes with data;
a program raises it for files it trusts that were made with more.

## Parameters

| Parameter | Description |
|---|---|
| `in` | the stream the file comes from |
| `passphrase` | the passphrase |
| `max_work_factor` | the most work accepted: N = 2^max_work_factor, 18 (256 MiB) by default |

## Return value

The reader, a handle of a new state.

## Complexity

Constant.

## Exceptions

`std::invalid_argument` when `in` is an empty reader (default-constructed, or made of an empty stream or a null
pointer); nothing is made.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer file(crypto::age::encrypt_with_passphrase(string("abc").as_span(),
                                                         crypto::secret_text("pass").as_span(),
                                                         {.work_factor = 10}));
    auto r = crypto::age::reader::with_passphrase(file, crypto::secret_text("pass").as_span());
    println("{}", r.read_all_text().value());
}
```

Output:

```text
abc
```

## See also

- [(constructor)](age-reader.md): for an identity
- [sgcl::crypto::age::reader](README.md)
