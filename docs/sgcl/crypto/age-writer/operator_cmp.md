[sgcl](../../README.md) › [crypto](../README.md) › [age](../age.md) › [writer](README.md)

# sgcl::crypto::age::operator== (sgcl::crypto::age::writer)

```cpp
friend bool operator==(const writer& a, const writer& b) noexcept;
```

Whether two handles share one writer: a copy and the writer it was copied from are equal, two writers made by two
constructions are not, even over one stream. Two that hold none are equal. `!=` is made from it by the compiler.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the writers compared |

## Return value

`true` when the two hold the same writer, or both none.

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
    auto to = crypto::age::identity::generate().to_recipient();
    io::buffer file;
    crypto::age::writer a(file, to);
    crypto::age::writer b = a;
    crypto::age::writer c(file, to);
    println("{} {} {}", a == b, a == c, crypto::age::writer() == crypto::age::writer());
}
```

Output:

```text
true false true
```

## See also

- [(constructor)](age-writer.md): a copy that shares the writer
- [sgcl::crypto::age::writer](README.md)
