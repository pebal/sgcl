[sgcl](../../README.md) › [io](../README.md) › [random_source](README.md)

# sgcl::io::random_source::stream_size

```cpp
expected<uint64_t, error> stream_size() const;
```

Returns the size of the source, the position kept: the class's own `stream_size`, which both families ask for — a
file's by `fstat`, a class of the program's as it wrote it; for a hidden state of the library without one, the
end, the position and back by `seek`. What an archive's directory at the end is found by.

## Parameters

None.

## Return value

The size in bytes, or the error of the class's call.

## Complexity

That of the class's `stream_size`: one system call for a file.

## Exceptions

- `std::logic_error` when the value is empty (default-constructed).
- What the class's own `stream_size` throws.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

// A file opened to read and write: a stream both ways, with a position
constexpr io::open_flags rw = io::open_flags::read | io::open_flags::write |
                              io::open_flags::create | io::open_flags::truncate;

int main() {
    io::file f = io::open("size.bin", rw).value();
    f.write("0123456789");
    f.seek(4);
    io::random_source src = f;
    println("{} {}", *src.stream_size(), *src.tell());
    if (auto done = f.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
10 4
```

## See also

- [file::stream_size](../file/stream_size.md): a file's own, by `fstat`
- [mixin::seeker::stream_size](../mixin/seeker/stream_size.md): the provider's, over `seek`
- [sgcl::io::random_source](README.md)
