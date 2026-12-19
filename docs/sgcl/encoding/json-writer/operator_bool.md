[sgcl](../../README.md) › [encoding](../README.md) › [json](../json/README.md) › [writer](README.md)

# sgcl::encoding::json::writer::operator bool

```cpp
explicit operator bool() const noexcept;
```

Whether the handle holds a writer: `false` for a default-constructed writer and its copies, `true` for one made over
a stream and its copies, a writer moved from included. A writer that holds a mistake or whose stream failed is still
held ([flush](flush.md) reports it).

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
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::json::writer w;
    println("{}", bool(w));
    w = encoding::json::writer(io::stdout);
    println("{}", bool(w));
}
```

Output:

```text
false
true
```

## See also

- [(constructor)](json-writer.md): an empty writer
- [sgcl::encoding::json::writer](README.md)
