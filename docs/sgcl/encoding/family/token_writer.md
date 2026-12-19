[sgcl](../../README.md) › [encoding](../README.md) › [family](README.md)

# sgcl::encoding::family::token_writer

```cpp
#include <sgcl/encoding/family.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding::family {
    struct token_writer;  // flush() -> expected<void, io::error>, async_flush() -> task of the same
}
```

The family of the writers of a text a token or a record at a time over an [io::writer](../../io/writer/README.md):
whatever gathers what is written and hands it to the stream, `flush()`, the same in a task, `async_flush()`, and
declares the family in one line. Its members are [json::writer](../json-writer/README.md),
[xml::writer](../xml-writer/README.md) and [csv::writer](../csv-writer/README.md). The pieces are each format's own
— the values and members of JSON, the elements of XML, the records of CSV — and a function that writes them asks for
the format; the family is what every one of them ends with. The family is static: a function over it takes the full
class and calls its operations through its own type.

## Contract

What a function over `req::declares<encoding::family::token_writer> auto&` may call, on an object it may change.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `flush()` | `flush()`, exactly `expected<void, io::error>` | what was gathered written onto the stream; the stream's error or the first mistake made, kept for every later call | required | the stream's write of what was gathered |
| `async_flush()` | `async_flush()`, exactly `async::task<expected<void, io::error>>` | the same, as a task that gives its worker back while the stream waits | required | the same |

The contract asks for no `noexcept`.

## Implications

`token_writer` implies nothing and is implied by nothing.

## Provider

None. What a writer writes is its format's, and its members share the shape of a call and not a body.

## Value

None. A writer is written where it was made, and the stream under it is io's
[io::writer](../../io/writer/README.md).

## The form of a function

- A function over any writer takes the full class, `req::declares<encoding::family::token_writer> auto& w`, a
  reference it may write to, and calls `w.flush()`: the class's own member runs, a static call, and nothing is made
  at the call. A task takes the writer by value, moved in.
- A test checks membership with `static_assert(req::declares<T, encoding::family::token_writer>)`, and its negation
  for a type outside the family: [io::buffered_writer](../../io/buffered_writer/README.md), which has `flush()` and
  `async_flush()` of the same shape and declares nothing, the [builders](builder.md).

## A class of the program

A class joins by the line, `using families = sgcl::families<encoding::family::token_writer>;`, and the two members
of the contract's shape; every function of the form above takes it then.

## Satisfied by

- [json::writer](../json-writer/README.md), [xml::writer](../xml-writer/README.md),
  [csv::writer](../csv-writer/README.md);
- a class with the line and the two members.

Not by the streams of io ([io::buffered_writer](../../io/buffered_writer/README.md) and the rest), which write bytes
and declare no family of encoding, nor by the codecs' encoders or the [builders](builder.md), nor by a class with
the same members and no line.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

// Any token writer: what was gathered, onto the stream
void done(req::declares<encoding::family::token_writer> auto& w) {
    auto flushed = w.flush();
    println("flushed: {}", flushed.has_value());
}

int main() {
    io::buffer out;
    encoding::json::writer j(out);
    j.value(42);
    done(j);
    encoding::csv::writer c(out);
    c.write({"name", "port"});
    done(c);
    print(out.text());
    println("{} {}", req::declares<encoding::xml::writer, encoding::family::token_writer>,
            req::declares<io::buffered_writer, encoding::family::token_writer>);
}
```

Output:

```text
flushed: true
flushed: true
42
name,port
true false
```

## See also

- [The families of encoding](README.md)
- [token_reader](token_reader.md): the readers of the same formats
- [json::writer](../json-writer/README.md), [xml::writer](../xml-writer/README.md),
  [csv::writer](../csv-writer/README.md): the members
- [req::declares](../../core/req/declares.md)
