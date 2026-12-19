[sgcl](../../README.md) › [io](../README.md) › [random_source](README.md)

# sgcl::io::random_source::rewind

```cpp
expected<void, error> rewind() const;
```

Moves the position of the source back to its first byte: `seek(0, seek_from::begin)`, the position it returns
dropped. Derived over the class's `seek`, compiled once in the library.

## Parameters

None.

## Return value

Nothing, or the error of the seek, as the class gave it.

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
    io::file f = io::open("rewind.bin", rw).value();
    f.write("read twice");
    io::random_source src = f;
    src.rewind();
    println("{}", f.read_all_text().value());
    println("{}", src.rewind().has_value());
    println("{}", *src.tell());
    if (auto done = f.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
read twice
true
0
```

## See also

- [seek](seek.md), [tell](tell.md)
- [sgcl::io::random_source](README.md)
