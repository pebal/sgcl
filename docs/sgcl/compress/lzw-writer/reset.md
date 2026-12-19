[sgcl](../../README.md) › [compress](../README.md) › [lzw](../lzw/README.md) › [writer](README.md)

# sgcl::compress::lzw::writer::reset

```cpp
void reset(const io::writer& out) const;
```

Starts a new stream into `out` with the same order and literal width: the encoder's table kept and cleared while the
old stream's work goes on, nothing of the old stream carried over. The writer is open again and its error cleared.
What the old stream did not close is dropped. Once that work ended — at its [close](close.md) or its first error — the
writer let go of its encoder, and the reset makes a new one. A program that writes many streams may reset one writer,
which keeps its handle and its state; the encoder and its table are made again for each stream after a close.

## Parameters

| Parameter | Description |
|---|---|
| `out` | the writer the new stream goes to |

## Return value

None.

## Complexity

Constant.

## Exceptions

- `std::logic_error` when the writer is an empty handle (default-constructed).
- `std::invalid_argument` when `out` is an empty writer (default-constructed, or made of an empty stream or a null
  pointer); the stream is left as it was.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    compress::lzw::writer w(io::buffer(), compress::lzw::order::msb, 8);
    for (string text : {"first", "second"}) {
        io::buffer sink;
        w.reset(sink);
        w.write(text);
        if (auto done = w.close(); !done) println("{}", done.error().message());
        compress::lzw::reader r(sink, compress::lzw::order::msb, 8);
        println("{}", r.read_all_text().value_or(string()));
    }
}
```

Output:

```text
first
second
```

## See also

- [(constructor)](lzw-writer.md)
- [sgcl::compress::lzw::writer](README.md)
