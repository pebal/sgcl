[sgcl](../../README.md) › [compress](../README.md) › [gzip](../gzip/README.md) › [writer](README.md)

# sgcl::compress::gzip::writer::writer

```cpp
writer() noexcept = default;                        // (1)
explicit writer(const io::writer& out);             // (2)
writer(const io::writer& out, const options& o);    // (3)
writer(const writer& other) noexcept;               // (4), implicitly declared
writer(writer&& other) noexcept;                    // (5), implicitly declared
```

Constructs a writer that compresses what is written to it into `out`. Nothing is written to `out` yet: the header goes
before the first bytes.

1. A writer that holds none: `!w`. `operator bool` and `==` work on it, and every other operation throws
   `std::logic_error` at the call, an async form before its task is made; it is given a writer by an assignment.
2. The default options: level 6, an empty header.
3. The options given: the level and the header.
4. A handle of the same writer as `other`: one stream, one encoder and one error, shared.
5. The same; `other` keeps holding it, a move of the word being a copy.

## Parameters

| Parameter | Description |
|---|---|
| `out` | the writer the compressed bytes go to: any [io writer](../../io/writer/README.md), a file, a buffer, a socket |
| `o` | the level and the [header](../gzip_header.md) ([options](../gzip-options.md)) |
| `other` | the handle whose writer this one shares |

## Complexity

Constant: one managed state is made, and an encoder taken: the one the thread keeps when it is of the same level, else
a new one, whose tables are allocated.

## Exceptions

- (2–3) `std::invalid_argument` when `out` is an empty writer (default-constructed, or made of an empty stream or a
  null pointer); nothing is made.
- (1, 4–5) None.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    compress::gzip::header h;
    h.name = "report.csv";
    h.comment = "made by an example";

    io::buffer sink;
    compress::gzip::writer w(sink, {.level = compress::level::smallest, .header = h});
    w.write("day,visits\nmonday,12\n");
    if (auto done = w.close(); !done) println("{}", done.error().message());

    compress::gzip::reader r(sink);
    println("{}: {}", r.header()->name, r.header()->comment);
    print("{}", r.read_all_text().value_or(string()));
}
```

Output:

```text
report.csv: made by an example
day,visits
monday,12
```

## See also

- [close](close.md): the end of the stream
- [sgcl::compress::gzip::writer](README.md)
