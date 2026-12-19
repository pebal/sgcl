[sgcl](../../README.md) › [encoding](../README.md) › [xml](../xml/README.md) › [reader](README.md)

# sgcl::encoding::xml::reader::reader

```cpp
reader() noexcept = default;                              // (1)
explicit reader(const string& text) noexcept;             // (2)
reader(const string& text, const options& o) noexcept;    // (3)
explicit reader(const io::reader& in);                    // (4)
reader(const io::reader& in, const options& o);           // (5)
reader(const reader& other) noexcept;                     // (6), implicitly declared
reader(reader&& other) noexcept;                          // (7), implicitly declared
```

Constructs a reader. Nothing is read until the first call that asks for a token.

1. An empty reader: `!r`. `operator bool` and `==` work on it, and every other operation throws `std::logic_error`;
   it is given a reader by an assignment.
2. A reader of the document in `text`, with the default [options](../xml-options.md). The reader holds the string,
   which is shared, not copied.
3. The same with the options `o`.
4. A reader of the document a stream brings, read as the tokens are asked for, with the default options.
5. The same with the options `o`.
6. A handle of the same reader as `other`: one position, one token peeked, one error, shared. A read through either
   advances both.
7. The same; `other` stays the same reader, a move of the word being a copy.

Each of (2–5) makes the reader's state, one managed allocation ([How it works](README.md#how-it-works)).

## Parameters

| Parameter | Description |
|---|---|
| `text` | the document, in UTF-8, UTF-16 or an encoding its declaration names |
| `in` | the stream that brings the document |
| `o` | what is accepted and kept: the limits, the comments, the white space |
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
    encoding::xml::options o;
    o.keep_comments = true;
    encoding::xml::reader r("<log><!-- start --><line>up</line></log>", o);
    r.next();
    while (auto node = r.read()) {
        println(node->to_string());
    }

    io::write_file("log.xml", "<log><line>down</line></log>").value();
    encoding::xml::reader from_file(io::open("log.xml").value());
    from_file.next();
    println(from_file.read()->text());
}
```

Output:

```text
<!-- start -->
<line>up</line>
down
```

A copy is the same reader: the token one reads, the other does not read again.

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::xml::reader r;
    println("{}", bool(r));
    r = encoding::xml::reader("<a><b/></a>");
    encoding::xml::reader same = r;
    println(r.next()->name());
    println(same.next()->name());
}
```

Output:

```text
false
a
b
```

## See also

- [operator=](operator_assign.md): takes another reader over
- [xml::parse](../xml/parse.md): a document read whole
- [sgcl::encoding::xml::reader](README.md)
