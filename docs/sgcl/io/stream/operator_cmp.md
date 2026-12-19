[sgcl](../../README.md) › [io](../README.md) › [stream](README.md)

# sgcl::io::operator== (sgcl::io::stream)

```cpp
friend bool operator==(const stream& a, const stream& b) noexcept;
```

Checks whether `a` and `b` hold the same stream: the same object. Two values made of copies of one handle hold its
one object, and are equal; two values of two files are not. Two empty values are equal. `!=` is the negation.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the values to compare |

## Return value

`true` when both hold the same stream, or both are empty.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::file f = io::create("cmp.bin").value();
    io::file copy = f;  // the same file
    io::stream a = f;
    io::stream b = copy;
    io::stream c = io::create("cmp2.bin").value();
    println("{} {} {}", a == b, a == c, io::stream() == io::stream());
    if (auto done = a.close(); !done) println("{}", done.error().message());
    if (auto done = c.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
true false true
```

## See also

- [sgcl::io::stream](README.md)
