[sgcl](../../README.md) › [io](../README.md) › [random_source](README.md)

# sgcl::io::random_source::operator bool

```cpp
explicit operator bool() const noexcept;
```

Checks whether the value holds a source. A default-constructed value holds none, and so does one made of an empty
handle (a default-constructed [file](../file/README.md)) or of a null pointer to a source of the program's.

## Parameters

None.

## Return value

`true` when the value holds a source, `false` when it is empty.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::random_source none;
    io::file no_file;
    io::random_source from_empty = no_file;
    io::random_source open = io::create("bool.bin").value();
    println("{} {} {}", bool(none), bool(from_empty), bool(open));
}
```

Output:

```text
false false true
```

## See also

- [(constructor)](random_source.md)
- [sgcl::io::random_source](README.md)
