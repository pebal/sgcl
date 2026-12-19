[sgcl](../../README.md) › [compress](../README.md) › [zlib](../zlib/README.md) › [reader](README.md)

# sgcl::compress::zlib::reader::reader

```cpp
reader() noexcept = default;                       // (1)
explicit reader(const io::reader& in);             // (2)
reader(const io::reader& in, const options& o);    // (3)
reader(const reader& other) noexcept;              // (4), implicitly declared
reader(reader&& other) noexcept;                   // (5), implicitly declared
```

Constructs a reader of what the data read from `in` decompresses to. Nothing is read yet: the first read reads the
header.

1. A reader that holds none: `!r`. `operator bool` and `==` work on it, and every other operation throws
   `std::logic_error` at the call, an async form before its task is made; it is given a reader by an assignment.
2. A reader with no dictionary.
3. A reader with the dictionary of the options (its level is not read): the bytes are copied, and of more than 32 KB
   the last 32 KB are the history; it is used when the stream names it by its Adler-32, and a stream that names
   another is `errc::dictionary_required`.
4. A handle of the same reader as `other`: one position, one decoder and one error, shared.
5. The same; `other` keeps holding it, a move of the word being a copy.

## Parameters

| Parameter | Description |
|---|---|
| `in` | the reader the compressed bytes come from |
| `o` | the dictionary the stream was made with ([options](../zlib-options.md)) |
| `other` | the handle whose reader this one shares |

## Complexity

Constant: one managed state is made, with the decoder (about 14 KB of plain memory) and a window of 1 KB; the input
comes with the first read.

## Exceptions

- (2–3) `std::invalid_argument` when `in` is an empty reader (default-constructed, or made of an empty stream or a
  null pointer); nothing is made.
- (1, 4–5) None.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    string sample = "{\"user\": \"\", \"action\": \"\", \"time\": \"\"}";
    compress::zlib::options o{.dictionary = slice<const byte>(sample)};
    string message = "{\"user\": \"ann\", \"action\": \"login\", \"time\": \"09:30\"}";
    auto packed = compress::zlib::compress(message, o);
    println("{} bytes into {}", message.size(), packed.size());

    compress::zlib::reader r{io::buffer(packed), o};
    println("{}", r.read_all_text().value_or(string()));
}
```

Output:

```text
51 bytes into 33
{"user": "ann", "action": "login", "time": "09:30"}
```

## See also

- [read](read.md)
- [sgcl::compress::zlib::reader](README.md)
