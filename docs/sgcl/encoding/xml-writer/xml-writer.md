[sgcl](../../README.md) › [encoding](../README.md) › [xml](../xml/README.md) › [writer](README.md)

# sgcl::encoding::xml::writer::writer

```cpp
writer() noexcept = default;                                         // (1)
explicit writer(const io::writer& out, const style& s = compact);    // (2)
writer(const writer& other) noexcept;                                // (3), implicitly declared
writer(writer&& other) noexcept;                                     // (4), implicitly declared
```

Constructs a writer.

1. An empty writer: `!w`. `operator bool` and `==` work on it, and every other operation throws `std::logic_error`;
   it is given a writer by an assignment.
2. A writer onto the stream `out`, writing in the style `s`: on one line by default, or indented by `s.indent`
   spaces a level; with `s.declaration`, the XML declaration is the first thing gathered. Nothing is written onto
   the stream before [flush](flush.md). Its state is made, one managed allocation
   ([How it works](README.md#how-it-works)).
3. A handle of the same writer as `other`: one text gathered, one stream, the elements open, one mistake, shared.
   What either writes goes into the one text, and a flush through either writes it.
4. The same; `other` stays the same writer, a move of the word being a copy.

## Parameters

| Parameter | Description |
|---|---|
| `out` | the stream the text is written onto |
| `s` | the indentation and the XML declaration ([style](../xml-style.md)); `compact` by default |
| `other` | the writer whose state this one shares |

## Complexity

Constant.

## Exceptions

- (1), (3–4) None.
- (2) `std::invalid_argument` when `out` is an empty writer (default-constructed, or made of an empty stream or a
  null pointer); nothing is made.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::xml::writer w(io::stdout, encoding::xml::pretty);
    w.start("list").start("item").text("one").end().start("item").end().end();
    w.flush().value();
    println();
}
```

Output:

```text
<list>
  <item>one</item>
  <item/>
</list>
```

A copy is the same writer: what both write goes out in one text, its elements closed in order.

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::xml::writer w;
    println("{}", bool(w));
    w = encoding::xml::writer(io::stdout);
    encoding::xml::writer same = w;
    w.start("note");
    same.text("kept").end();
    w.flush().value();
    println();
}
```

Output:

```text
false
<note>kept</note>
```

## See also

- [flush](flush.md): what was gathered onto the stream
- [operator=](operator_assign.md): another writer taken over
- [style](../xml-style.md)
- [sgcl::encoding::xml::writer](README.md)
