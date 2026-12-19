[sgcl](../../README.md) › [crypto](../README.md) › [age](../age.md) › [writer](README.md)

# sgcl::crypto::age::writer::with_passphrase

```cpp
static writer with_passphrase(const io::writer& out, span<const byte> passphrase,
                              int work_factor = 18);
```

A writer into `out` of a file under `passphrase`: scrypt of N = 2^`work_factor` wraps the file key, computed now.
Nothing of the passphrase is kept, and the file key is zeroed before the call returns; the payload key stays in the
writer's state until [close](close.md).

## Parameters

| Parameter | Description |
|---|---|
| `out` | the stream the file goes to |
| `passphrase` | the passphrase, bytes (a text through `as_span()`) |
| `work_factor` | scrypt's, 1 to 30; 18 by default |

## Return value

The writer, a handle of a new state.

## Complexity

scrypt's: 2^work_factor blocks of 1 KiB.

## Exceptions

- `std::invalid_argument` when `out` is an empty writer (default-constructed, or made of an empty stream or a null
  pointer); nothing is made, before the passphrase's work.
- `invalid_argument` when `work_factor` is outside 1..30.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer file;
    auto w = crypto::age::writer::with_passphrase(file, crypto::secret_text("pass").as_span(), 10);
    w.write("hello");
    if (auto done = w.close(); !done) println("{}", done.error().message());
    println("{}", string(crypto::age::decrypt_with_passphrase(file.data(),
                                                              crypto::secret_text("pass").as_span())
                             .value()));
}
```

Output:

```text
hello
```

## See also

- [(constructor)](age-writer.md): to recipients
- [sgcl::crypto::age::writer](README.md)
