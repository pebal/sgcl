[sgcl](../../README.md) › [crypto](../README.md) › [age](../age.md) › [reader](README.md)

# sgcl::crypto::age::operator== (sgcl::crypto::age::reader)

```cpp
friend bool operator==(const reader& a, const reader& b) noexcept;
```

Whether two handles share one reader: a copy and the reader it was copied from are equal, two readers made by two
constructions are not, even over one stream. Two that hold none are equal. `!=` is made from it by the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the readers compared |

## Return value

`true` when the two hold the same reader, or both none.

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
    auto id = crypto::age::identity::generate();
    io::buffer file(crypto::age::encrypt(string("abc").as_span(), id.to_recipient()));
    crypto::age::reader a(file, id);
    crypto::age::reader b = a;
    crypto::age::reader c(file, id);
    println("{} {} {}", a == b, a == c, crypto::age::reader() == crypto::age::reader());
}
```

Output:

```text
true false true
```

## See also

- [(constructor)](age-reader.md): a copy that shares the reader
- [sgcl::crypto::age::reader](README.md)
