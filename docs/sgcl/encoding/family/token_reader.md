[sgcl](../../README.md) › [encoding](../README.md) › [family](README.md)

# sgcl::encoding::family::token_reader

```cpp
#include <sgcl/encoding/family.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding::family {
    struct token_reader;  // next() -> optional<X>, async_next() -> task of the same,
                          // last_error() -> const optional<error>&
}
```

The family of the readers of a text a token or a record at a time: whatever gives the next token or record,
`next()`, `nullopt` at the end or at the first error, the same in a task, `async_next()`, says what stopped it,
`last_error()`, and declares the family in one line. Its members are [json::reader](../json-reader/README.md),
[xml::reader](../xml-reader/README.md) and [csv::reader](../csv-reader/README.md). What a token is — its kinds, its
text, a row of fields — is each format's own, and so are the observers only some have (`depth`, `offset`, `header`,
`line`) and the typed reads (`read<T>()`). The family is static: a function over it takes the full class and calls
its operations through its own type.

## Contract

What a function over `req::declares<encoding::family::token_reader> auto&` may call.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `next()` | `next()`, giving an `optional<X>` of any `X` (`json::token`, `xml::token`, `csv::row`) | the next token or record; `nullopt` at the end of the text or at an error | required | the format's: linear in the bytes of the token or record read |
| `async_next()` | `async_next()`, exactly `async::task<R>` where `R` is the type `next()` gives | the same, as a task that gives its worker back while the stream under it waits | required | the same |
| `last_error()` | `last_error() const`, exactly `const optional<encoding::error>&` | the [error](../error/README.md) the reader stopped at, with its place; empty after a clean end | required | constant |

`next` and `async_next` advance the reader and are called on an object it may change; the contract asks for no
`noexcept`.

## Implications

`token_reader` implies nothing and is implied by nothing.

## Provider

None. What a reader does is its format's, and its members share the shape of a call and not a body.

## Value

None. A reader is read where it was made, a token at a time.

## The form of a function

- A function over any reader takes the full class, `req::declares<encoding::family::token_reader> auto& r`, a
  reference it may advance, and calls `r.next()`, `r.last_error()`: the class's own members run, a static call, and
  nothing is made at the call. A task takes the reader by value, moved in.
- A test checks membership with `static_assert(req::declares<T, encoding::family::token_reader>)`, and its negation
  for a type outside the family: [io::buffered_reader](../../io/buffered_reader/README.md), the values of a format, a
  class of the program with the three members and no line.

## A class of the program

A class joins by the line, `using families = sgcl::families<encoding::family::token_reader>;`, and the three members
of the contract's shape; every function of the form above takes it then.

## Satisfied by

- [json::reader](../json-reader/README.md), [xml::reader](../xml-reader/README.md),
  [csv::reader](../csv-reader/README.md);
- a class with the line and the three members.

Not by the streams of io ([io::buffered_reader](../../io/buffered_reader/README.md) and the rest), which read
bytes, nor by the codecs' decoders or the values of a format, nor by a class with the same members and no line.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

// Any token reader: how many tokens or records the text holds, and whether it ended well
size_t count(req::declares<encoding::family::token_reader> auto& r) {
    size_t n = 0;
    while (r.next()) {
        ++n;
    }
    return r.last_error() ? 0 : n;
}

int main() {
    encoding::json::reader j(R"({"a": [1, 2]})");
    encoding::xml::reader x("<a><b/>text</a>");
    encoding::csv::reader c("name,port\nweb,80\ndb,5432\n");
    println("{} {} {}", count(j), count(x), count(c));
    println("{} {}", req::declares<encoding::csv::reader, encoding::family::token_reader>,
            req::declares<io::buffered_reader, encoding::family::token_reader>);
}
```

Output:

```text
7 5 3
true false
```

## See also

- [The families of encoding](README.md)
- [token_writer](token_writer.md): the writers of the same formats
- [json::reader](../json-reader/README.md), [xml::reader](../xml-reader/README.md),
  [csv::reader](../csv-reader/README.md): the members
- [req::declares](../../core/req/declares.md)
