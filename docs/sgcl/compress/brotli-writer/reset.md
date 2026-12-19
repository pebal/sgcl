[sgcl](../../README.md) › [compress](../README.md) › [brotli](../brotli/README.md) › [writer](README.md)

# sgcl::compress::brotli::writer::reset

```cpp
void reset(const io::writer& out) const;
```

Starts a new stream into `out` with the same options: the buffers and the tables kept while the old stream's work goes
on, nothing of the old stream carried over. The writer is open again and its error cleared. What the old stream did
not close is dropped. Once that work ended — at its [close](close.md) or its first error — the writer let go of its
encoder, and the reset makes a new one. A program that writes many streams may reset one writer, which keeps its
handle and its state; the encoder is made again for each stream after a close.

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
    compress::brotli::writer w{io::buffer()};
    for (string text : {"first", "second"}) {
        io::buffer sink;
        w.reset(sink);
        w.write(text);
        if (auto done = w.close(); !done) println("{}", done.error().message());
        compress::brotli::reader r(sink);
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

- [(constructor)](brotli-writer.md)
- [sgcl::compress::brotli::writer](README.md)
