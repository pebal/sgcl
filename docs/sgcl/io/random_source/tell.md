[sgcl](../../README.md) › [io](../README.md) › [random_source](README.md)

# sgcl::io::random_source::tell

```cpp
expected<uint64_t, error> tell() const;
```

Returns the position of the source, counted from its first byte: `seek(0, seek_from::current)`, which moves
nothing. Derived over the class's `seek`, compiled once in the library.

## Parameters

None.

## Return value

The position, or the error of the seek, as the class gave it.

## Complexity

One seek.

## Exceptions

- `std::logic_error` when the value is empty (default-constructed).
- What the class's own `seek` throws.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

// A file opened to read and write: a stream both ways, with a position
constexpr io::open_flags rw = io::open_flags::read | io::open_flags::write |
                              io::open_flags::create | io::open_flags::truncate;

int main() {
    io::file f = io::open("tell.bin", rw).value();
    f.write("0123456789");
    io::random_source src = f;
    println("{}", *src.tell());
    src.seek(4);
    println("{}", *src.tell());
    if (auto done = f.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
10
4
```

## See also

- [seek](seek.md), [rewind](rewind.md)
- [sgcl::io::random_source](README.md)
