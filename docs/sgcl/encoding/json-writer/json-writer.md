[sgcl](../../README.md) › [encoding](../README.md) › [json](../json/README.md) › [writer](README.md)

# sgcl::encoding::json::writer::writer

```cpp
writer() noexcept = default;                      // (1)
explicit writer(const io::writer& out);           // (2)
writer(const io::writer& out, const style& s);    // (3)
writer(const writer& other) noexcept;             // (4), implicitly declared
writer(writer&& other) noexcept;                  // (5), implicitly declared
```

Constructs a writer. A writer into a stream writes nothing until [flush](flush.md). Anything with a `write` is a
stream: a file, a connection, an [io::buffer](../../io/buffer/README.md), `io::stdout`, an encoder of the module, a
callable.

1. An empty writer: `!w`. `operator bool` and `==` work on it, and every other operation throws `std::logic_error`;
   it is given a writer by an assignment.
2. A writer into `out`, the text compact, with no space at all, as [json::compact](../json/README.md#member-objects)
   lays it out. Its state is made, one managed allocation ([How it works](README.md#how-it-works)).
3. The same, the text laid out by `s`: [json::pretty](../json/README.md#member-objects) indents by two spaces, as Go's
   `SetIndent("", "  ")`; a [style](../json-style.md) of one's own sets the indent, the escape of `<`, `>` and `&`,
   and whether the keys of a hash map of a typed value are sorted.
4. A handle of the same writer as `other`: one text gathered, one stream, one mistake, shared. What either writes
   goes into the one text, and a flush through either writes it.
5. The same; `other` stays the same writer, a move of the word being a copy.

## Parameters

| Parameter | Description |
|---|---|
| `out` | the stream the text is handed to |
| `s` | how the text is laid out |
| `other` | the writer whose state this one shares |

## Complexity

Constant.

## Exceptions

- (1), (4–5) None.
- (2–3) `std::invalid_argument` when `out` is an empty writer (default-constructed, or made of an empty stream or a
  null pointer); nothing is made.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer compact;
    encoding::json::writer a(compact);
    a.begin_object().key("tag").value("<b>").end_object();
    a.flush();
    print("{}", compact.text());

    encoding::json::style s;
    s.indent = 4;
    s.escape_html = true;
    io::buffer laid_out;
    encoding::json::writer b(laid_out, s);
    b.begin_object().key("tag").value("<b>").end_object();
    b.flush();
    print("{}", laid_out.text());
}
```

Output:

```text
{"tag":"<b>"}
{
    "tag": "\u003cb\u003e"
}
```

A copy is the same writer: what both write goes out in one text, its structure checked as one.

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::json::writer w;
    println("{}", bool(w));
    w = encoding::json::writer(io::stdout);
    encoding::json::writer same = w;
    w.begin_object().key("id");
    same.value(7).end_object();
    w.flush().value();
}
```

Output:

```text
false
{"id":7}
```

## See also

- [json::style](../json-style.md): how the text is laid out
- [flush](flush.md): the text to the stream
- [io streams](../../io/README.md)
- [sgcl::encoding::json::writer](README.md)
