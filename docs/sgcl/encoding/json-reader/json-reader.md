[sgcl](../../README.md) › [encoding](../README.md) › [json](../json/README.md) › [reader](README.md)

# sgcl::encoding::json::reader::reader

```cpp
reader() noexcept = default;                              // (1)
explicit reader(const string& text) noexcept;             // (2)
reader(const string& text, const options& o) noexcept;    // (3)
explicit reader(const io::reader& in);                    // (4)
reader(const io::reader& in, const options& o);           // (5)
reader(const reader& other) noexcept;                     // (6), implicitly declared
reader(reader&& other) noexcept;                          // (7), implicitly declared
```

Constructs a reader. Nothing is read yet: the first token is scanned by the first call that asks for it.

- (1) An empty reader: `!r`. `operator bool` and `==` work on it, and every other operation throws `std::logic_error`;
  it is given a reader by an assignment.
- (2–3) A reader of a text in memory. The reader holds the string, which is immutable, and reads it where it lies:
  no block, no copy, and no call of it ever waits.
- (4–5) A reader of a stream, read a block at a time on the thread that calls a method, or in a task by the
  `async_` forms. Anything with a `read` is a stream: a file (`encoding::json::reader r(io::open("events.json"));`),
  a connection, an [io::buffer](../../io/buffer/README.md), a decoder of the module, a callable.
- (2), (4) With the default [options](../json-options.md), Go's v2's.
- (2–5) The reader's state is made, one managed allocation ([How it works](README.md#how-it-works)).
- (6) A handle of the same reader as `other`: one position, one block, one error, shared. A read through either
  advances both.
- (7) The same; `other` stays the same reader, a move of the word being a copy.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the JSON text: one value, or several one after another |
| `in` | the stream the text is read from |
| `o` | what the reader accepts: the depth, duplicate keys, invalid UTF-8, unknown fields of a typed read, the longest token of a stream |
| `other` | the reader whose state this one shares |

## Complexity

Constant.

## Exceptions

- (1–3), (6–7) None.
- (4–5) `std::invalid_argument` when `in` is an empty reader (default-constructed, or made of an empty stream or a
  null pointer); nothing is made.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    string text = R"({"a": 1, "a": 2})";
    encoding::json::reader strict(text);
    println("{}", strict.read().has_value());
    println(strict.last_error()->message());

    encoding::json::options o;
    o.allow_duplicate_keys = true;
    encoding::json::reader lax(text, o);
    println(lax.read()->to_string());

    io::buffer in("[1, 2] [3]");
    encoding::json::reader stream(in);
    while (stream.more()) {
        println(stream.read()->to_string());
    }
}
```

Output:

```text
false
1:10: duplicate key "a"
{"a":2}
[1,2]
[3]
```

A copy is the same reader, and a reader made empty is given one by an assignment:

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::json::reader r;
    println("{}", bool(r));
    r = encoding::json::reader("[1, 2, 3]");
    encoding::json::reader same = r;
    r.next();
    println(same.next()->text());
    println("{}", r.depth() == same.depth());
}
```

Output:

```text
false
1
true
```

## See also

- [json::options](../json-options.md): what a reader accepts
- [json::parse](../json/parse.md): one value of a text or a stream at once
- [io streams](../../io/README.md)
- [sgcl::encoding::json::reader](README.md)
