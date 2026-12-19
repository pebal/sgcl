[sgcl](../../README.md) › [crypto](../README.md) › [age](../age.md) › [writer](README.md)

# sgcl::crypto::age::writer::operator bool

```cpp
explicit operator bool() const noexcept;
```

Whether the handle holds a writer: `false` for a default-constructed writer, `true` for one made by a
[constructor](age-writer.md) or [with_passphrase](with_passphrase.md) and for its copies.

## Parameters

None.

## Return value

`true` when the handle holds a writer.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::age::writer w;
    println("{}", bool(w));
    io::buffer file;
    w = crypto::age::writer(file, crypto::age::identity::generate().to_recipient());
    println("{}", bool(w));
}
```

Output:

```text
false
true
```

## See also

- [(constructor)](age-writer.md): a writer that holds none
- [sgcl::crypto::age::writer](README.md)
