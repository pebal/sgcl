[sgcl](../../README.md) › [io](../README.md) › [random_source](README.md)

# sgcl::io::random_source::seek

```cpp
expected<uint64_t, error> seek(int64_t offset, seek_from from = seek_from::begin) const;
```

Moves the position of the source to `offset` counted from `from` ([seek_from](../seek_from.md): the first byte, the
position, the end): the class's own `seek`. The position is the one a read from the position uses, not the one a
[read_at](read_at.md) is given.

## Parameters

| Parameter | Description |
|---|---|
| `offset` | how far, from `from`; negative to go back |
| `from` | where the offset counts from |

## Return value

The new position, counted from the first byte; or the error of the class's seek (a position before the first
byte, a closed file).

## Complexity

That of the class's seek: a system call for a file.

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
    io::file f = io::open("seek.bin", rw).value();
    f.write("0123456789");
    io::random_source src = f;
    println("{}", *src.seek(-3, io::seek_from::end));
    println("{}", f.read_all_text().value());
    println("{}", *src.seek(2));
    if (auto done = f.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
7
789
2
```

## See also

- [tell](tell.md), [rewind](rewind.md): derived over `seek`
- [seek_from](../seek_from.md): where an offset counts from
- [sgcl::io::random_source](README.md)
