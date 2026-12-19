[sgcl](../../README.md) › [compress](../README.md) › [snappy](README.md)

# sgcl::compress::snappy::compress_block

```cpp
static vector<byte> compress_block(span<const byte> data);    // (1)
static vector<byte> compress_block(string_view text);         // (2)
```

Compresses the data into one block of Snappy's block format, what `snappy::Compress` makes: the length as a varint,
then the elements, the data cut into fragments of 64 KB compressed each on its own. No checksum: a format that
carries the block checks it, or the [framing format](compress.md) does. The length's varint holds less than 2^32: a
block takes fewer than 4 GiB, and more is refused before a byte is read; the framing format takes any size.

1. The bytes of `data`.
2. The bytes of the text, read where they lie. The text is only read, so it is taken as a
   [string_view](../../core/aliases.md), as [compress](compress.md) takes it: a string or a piece of one, a
   `std::string`, a literal or a pointer, each up to its NUL; a text built on each call (a type with only an
   `as_string()`) is passed as its `.as_string()`. A `vector<byte>`, a `slice<const byte>` or a span goes to (1).

## Parameters

| Parameter | Description |
|---|---|
| `data` | the bytes to compress |
| `text` | the text to compress, its bytes as they are (UTF-8) |

## Return value

The block, a new vector: at most the data's size, a sixth of it more, and 32 bytes.

## Complexity

Linear in the size of the data.

## Exceptions

`invalid_argument` when the data is 2^32 bytes or longer.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    string text = string("a block without framing, ").repeat(40);
    vector<byte> block = compress::snappy::compress_block(text);
    println("{} bytes into {}", text.size(), block.size());
    println("{}", compress::snappy::decompress_block(block)->size());
}
```

Output:

```text
1000 bytes into 76
1000
```

## See also

- [decompress_block](decompress_block.md): the other way
- [compress](compress.md): the framing format
- [sgcl::compress::snappy](README.md)
