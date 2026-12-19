[sgcl](../../README.md) › [io](../README.md) › [random_source](README.md)

# sgcl::io::operator== (sgcl::io::random_source)

```cpp
friend bool operator==(const random_source& a, const random_source& b) noexcept;
```

Checks whether `a` and `b` hold the same source: the same object. Two values made of copies of one handle hold its
one object, and are equal; two values of two files are not. Two empty values are equal. `!=` is the negation.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the values to compare |

## Return value

`true` when both hold the same source, or both are empty.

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
    io::random_source a = f;
    io::random_source b = copy;
    io::random_source c = io::create("cmp2.bin").value();
    println("{} {} {}", a == b, a == c, io::random_source() == io::random_source());
}
```

Output:

```text
true false true
```

## See also

- [sgcl::io::random_source](README.md)
