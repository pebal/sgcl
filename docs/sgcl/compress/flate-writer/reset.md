[sgcl](../../README.md) › [compress](../README.md) › [flate](../flate/README.md) › [writer](README.md)

# sgcl::compress::flate::writer::reset

```cpp
void reset(const io::writer& out) const;
```

Starts a new stream into `out` with the same options: the encoder's memory kept while the old stream's work goes on,
nothing of the old stream carried over (the dictionary given to the constructor is the history again). The writer is
open again and its error cleared. What the old stream did not close is dropped, as the destructor drops it. Once that
work ended — at its [close](close.md) or its first error — the writer gave its encoder back to the thread, and the
reset takes one again, the thread's own when it is of the same level.

A program that writes many small streams (a response each) resets one writer instead of making a new one, and does
not allocate the encoder's tables again.

## Parameters

| Parameter | Description |
|---|---|
| `out` | the writer the new stream goes to |

## Return value

None.

## Complexity

Constant; the encoder's tables are cleared.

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
    compress::flate::writer w{io::buffer()};
    for (string text : {"first", "second"}) {
        io::buffer sink;
        w.reset(sink);
        w.write(text);
        if (auto done = w.close(); !done) println("{}", done.error().message());
        compress::flate::reader r(sink);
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

- [(constructor)](flate-writer.md)
- [sgcl::compress::flate::writer](README.md)
