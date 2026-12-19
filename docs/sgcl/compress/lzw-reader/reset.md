[sgcl](../../README.md) › [compress](../README.md) › [lzw](../lzw/README.md) › [reader](README.md)

# sgcl::compress::lzw::reader::reset

```cpp
void reset(const io::reader& in) const;
```

Starts reading a new stream from `in` with the same order and literal width: the decoder's memory kept while the old
stream's work goes on, nothing of the old stream carried over, the error cleared. The old `in` is not closed. Once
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
    auto lsb = compress::lzw::order::lsb;
    compress::lzw::reader r{io::buffer(compress::lzw::compress(string("first").as_span(), lsb, 8)), lsb, 8};
    println("{}", r.read_all_text().value_or(string()));
    r.reset(io::buffer(compress::lzw::compress(string("second").as_span(), lsb, 8)));
    println("{}", r.read_all_text().value_or(string()));
}
```

Output:

```text
first
second
```

## See also

- [(constructor)](lzw-reader.md)
- [sgcl::compress::lzw::reader](README.md)
