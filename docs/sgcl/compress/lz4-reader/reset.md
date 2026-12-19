[sgcl](../../README.md) › [compress](../README.md) › [lz4](../lz4/README.md) › [reader](README.md)

# sgcl::compress::lz4::reader::reset

```cpp
void reset(const io::reader& in) const;
```

Starts reading a new stream from `in`: the decoder's memory kept while the old stream's work goes on, nothing of the
old stream carried over, the error cleared, the settings of the constructor kept. The old `in` is not closed. Once
that work ended — at the end of the data, at its first error, at its [close](close.md) — the reader let go of it, and
the reset makes it again.

## Parameters

| Parameter | Description |
|---|---|
| `in` | the reader the new stream comes from |

## Return value

None.

## Complexity

Constant.

## Exceptions

- `std::logic_error` when the reader is an empty handle (default-constructed).
- `std::invalid_argument` when `in` is an empty reader (default-constructed, or made of an empty stream or a null
  pointer); the stream is left as it was.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    compress::lz4::reader r{io::buffer(compress::lz4::compress("first"))};
    println("{}", r.read_all_text().value_or(string()));
    r.reset(io::buffer(compress::lz4::compress("second")));
    println("{}", r.read_all_text().value_or(string()));
}
```

Output:

```text
first
second
```

## See also

- [(constructor)](lz4-reader.md)
- [sgcl::compress::lz4::reader](README.md)
