[sgcl](../../README.md) › [crypto](../README.md) › [age](../age.md) › [reader](README.md)

# sgcl::crypto::age::reader::operator bool

```cpp
explicit operator bool() const noexcept;
```

Whether the handle holds a reader: `false` for a default-constructed reader, `true` for one made by a
[constructor](age-reader.md) or [with_passphrase](with_passphrase.md) and for its copies.

## Parameters

None.

## Return value

`true` when the handle holds a reader.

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
    crypto::age::reader r;
    println("{}", bool(r));
    auto id = crypto::age::identity::generate();
    io::buffer file(crypto::age::encrypt(string("abc").as_span(), id.to_recipient()));
    r = crypto::age::reader(file, id);
    println("{}", bool(r));
}
```

Output:

```text
false
true
```

## See also

- [(constructor)](age-reader.md): a reader that holds none
- [sgcl::crypto::age::reader](README.md)
