[sgcl](../../README.md) › [compress](../README.md) › [flate](../flate/README.md) › [writer](README.md)

# sgcl::compress::flate::writer::operator bool

```cpp
explicit operator bool() const noexcept;
```

Whether the handle holds a writer: `false` for a default-constructed writer, `true` for one made by a [constructor](flate-writer.md) and for its copies.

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
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    compress::flate::writer w;
    println("{}", bool(w));
    io::buffer sink;
    w = compress::flate::writer(sink);
    println("{}", bool(w));
}
```

Output:

```text
false
true
```

## See also

- [(constructor)](flate-writer.md): a writer that holds none
- [sgcl::compress::flate::writer](README.md)
