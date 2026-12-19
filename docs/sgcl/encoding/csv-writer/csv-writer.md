[sgcl](../../README.md) › [encoding](../README.md) › [csv](../csv/README.md) › [writer](README.md)

# sgcl::encoding::csv::writer::writer

```cpp
writer() noexcept = default;                        // (1)
explicit writer(const io::writer& out);             // (2)
writer(const io::writer& out, const options& o);    // (3)
writer(const writer& other) noexcept;               // (4), implicitly declared
writer(writer&& other) noexcept;                    // (5), implicitly declared
```

Constructs a writer.

1. An empty writer: `!w`. `operator bool` and `==` work on it, and every other operation throws `std::logic_error`;
   it is given a writer by an assignment.
2. A writer into the stream `out`: a file, a socket, an encoder, an [io::buffer](../../io/buffer/README.md),
   `io::stdout`, any [io::writer](../../io/writer/README.md), with a comma between the fields. The writer never
   closes it. Its state is made, one managed allocation ([How it works](README.md#how-it-works)).
3. The same, with the separator and the comment character of `o`, checked here as a reader checks them; the other
   options are a reader's.
4. A handle of the same writer as `other`: one text gathered, one stream, one mistake, shared. What either writes
   goes into the one text, and a flush through either writes it.
5. The same; `other` stays the same writer, a move of the word being a copy.

## Parameters

| Parameter | Description |
|---|---|
| `out` | the stream the text is written into |
| `o` | the options, of which the writer reads `separator` and `comment` |
| `other` | the writer whose state this one shares |

## Complexity

Constant.

## Exceptions

- (1), (4–5) None.
- (2–3) `std::invalid_argument` when `out` is an empty writer (default-constructed, or made of an empty stream or a
  null pointer); nothing is made.
- (3) `invalid_argument` when the separator is a quote, `'\r'`, `'\n'`, NUL or a byte past ASCII, or the comment
  character is the separator, a quote, a line ending or a byte past ASCII.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::csv::writer w(io::stdout, {.separator = '\t'});
    w.write({"a", "b c", "d\te"});
    w.flush().value();
}
```

Output:

```text
a	b c	"d	e"
```

A copy is the same writer: what both write goes out in one text.

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::csv::writer w;
    println("{}", bool(w));
    w = encoding::csv::writer(io::stdout);
    encoding::csv::writer same = w;
    w.write({"name", "port"});
    same.write({"web", "80"});
    w.flush().value();
}
```

Output:

```text
false
name,port
web,80
```

## See also

- [options](../csv-options.md): the separator
- [sgcl::encoding::csv::writer](README.md)
