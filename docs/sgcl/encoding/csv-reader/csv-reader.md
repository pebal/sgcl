[sgcl](../../README.md) › [encoding](../README.md) › [csv](../csv/README.md) › [reader](README.md)

# sgcl::encoding::csv::reader::reader

```cpp
reader() noexcept = default;                       // (1)
explicit reader(const string& text) noexcept;      // (2)
reader(const string& text, const options& o);      // (3)
explicit reader(const io::reader& in);             // (4)
reader(const io::reader& in, const options& o);    // (5)
reader(const reader& other) noexcept;              // (6), implicitly declared
reader(reader&& other) noexcept;                   // (7), implicitly declared
```

Constructs a reader at the start of its input. Nothing is read until the first record is asked for.

- (1) An empty reader: `!r`. `operator bool` and `==` work on it, and every other operation throws `std::logic_error`;
  it is given a reader by an assignment.
- (2–3) A reader of a text in memory, read where it is; the reader keeps the text alive.
- (4–5) A reader of a stream: a file, a socket, a decoder, an [io::buffer](../../io/buffer/README.md), any
  [io::reader](../../io/reader/README.md). It reads the stream a block at a time when a record is asked for, and never
  closes it.
- (2), (4) With the default [options](../csv-options.md): a comma, no comments, every record as long as the
  first.
- (3), (5) With the options given, checked here.
- (2–5) The reader's state is made, one managed allocation ([How it works](README.md#how-it-works)).
- (6) A handle of the same reader as `other`: one position, one block, one header, one error, shared. A read
  through either advances both.
- (7) The same; `other` stays the same reader, a move of the word being a copy.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the CSV text (a UTF-8 byte order mark at its start passed over) |
| `in` | the stream the text is read from |
| `o` | the separator, the comment character, Go's other settings and the bound of a record |
| `other` | the reader whose state this one shares |

## Complexity

Constant.

## Exceptions

- (1–2), (6–7) None.
- (3), (5) `invalid_argument` when the separator is a quote, `'\r'`, `'\n'`, NUL or a byte past ASCII, or the
  comment character is the separator, a quote, a line ending or a byte past ASCII.
- (4–5) `std::invalid_argument` when `in` is an empty reader (default-constructed, or made of an empty stream or a
  null pointer); nothing is made.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::csv::reader text("a,b\n");
    println("{}", text.next()->at(1));

    io::buffer in("x\ty\n");
    encoding::csv::reader stream(in, {.separator = '\t'});
    println("{}", stream.next()->at(1));

    try {
        encoding::csv::reader wrong("a\n", {.separator = '\n'});
    } catch (const invalid_argument& e) {
        println("{}", e.what());
    }
}
```

Output:

```text
b
y
sgcl::encoding::csv: the separator is a quote, a line ending, NUL or not ASCII
```

A copy is the same reader: the record one reads, the other does not read again.

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::csv::reader r;
    println("{}", bool(r));
    r = encoding::csv::reader("a,b\nc,d\n");
    encoding::csv::reader same = r;
    println("{}", r.next()->at(0));
    println("{}", same.next()->at(0));
}
```

Output:

```text
false
a
c
```

## See also

- [options](../csv-options.md): what the reader is given
- [next](next.md): the first record
- [sgcl::encoding::csv::reader](README.md)
