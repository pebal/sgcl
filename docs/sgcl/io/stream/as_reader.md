[sgcl](../../README.md) › [io](../README.md) › [stream](README.md)

# sgcl::io::stream::as_reader, as_writer

```cpp
reader as_reader() const;    // (1)
writer as_writer() const;    // (2)
```

The two halves of the stream, each a value of its own that holds the same object with the same owner.

1. The stream as an [io::reader](../reader/README.md): its `read`, `async_read`, `close` and the derived reads.
2. The stream as an [io::writer](../writer/README.md): its `write`, `async_write`, `close` and the derived writes.

An `io::stream` converts to either implicitly ([io::reader](../reader/reader.md) (9),
[io::writer](../writer/writer.md) (9)): a function that takes `const io::reader&` takes a stream. The conversion of an
empty value makes an empty half; these two throw. The name says what the object is, as `as_string` does, and not a
new value that describes it.

## Parameters

None.

## Return value

The half, holding the stream's object and sharing its owner.

## Complexity

Constant: a copy of the owner, one barrier store, and two words.

## Exceptions

`std::logic_error` when the value is empty (default-constructed).

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

// A file opened to read and write: a stream both ways, with a position
constexpr io::open_flags rw = io::open_flags::read | io::open_flags::write |
                              io::open_flags::create | io::open_flags::truncate;

int main() {
    io::file f = io::open("halves.bin", rw).value();
    io::stream s = f;
    io::writer out = s.as_writer();
    io::reader in = s;  // the conversion: as_reader()
    out.write("through the writer half");
    f.rewind();
    println("{}", in.read_all_text().value());
    println("{} {}", in == s.as_reader(), out == io::writer(f));  // the same object
    if (auto done = s.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
through the writer half
true true
```

## See also

- [reader](../reader/README.md), [writer](../writer/README.md)
- [sgcl::io::stream](README.md)
