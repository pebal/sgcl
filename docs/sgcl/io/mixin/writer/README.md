[sgcl](../../../README.md) › [io](../../README.md) › [mixin](../README.md)

# sgcl::io::mixin::writer\<D\>

```cpp
#include <sgcl/io/mixin/writer.h>   // or <sgcl/io.h>

namespace sgcl::io::mixin {
    template<class D>
    class writer;
}
```

`mixin::writer<D>`, the provider of [family::writer](../../family/writer.md), gives a class with
`write(span<const byte>)` (all of it written, or an error that says how far it got, as Go's `Write`) the rest of
what a writer does, as members by name: `write` of any data, the type telling what it is, and `copy_from` a reader.
Each member is the function of io of the same name over this object: `w.write("text")` is [io::write(w,
"text")](../../write.md), `w.copy_from(r)` is [io::copy(w, r)](../../copy.md). The `async_` members are the same for
a task, over `D`'s `async_write`.

`write` takes text — a [string](../../../core/string/README.md), a text slice (a line of a
[buffered_reader](../../buffered_reader/README.md), a piece of a string), a literal or a character array (to its first NUL),
a C string, a `std::string_view` — or one byte, each written from where it lies, with no string made: Go's
`io.WriteString`, a member of every writer of the library (a `file`, a `buffer`, a `buffered_writer`, the standard
streams, a connection, a gzip writer) and of a class of your own that derives the provider. The value
[io::writer](../../writer/README.md) has the same forms as members of its own.

## Rules

- `D` names itself as the argument (`class buffer : public mixin::writer<buffer>`), declares
  [family::writer](../../family/writer.md) in its own line and has `write(span<const byte>)` of the contract's
  shape; the bytes are written by that `write`, the provider adds the text and the byte, and declares nothing. A
  class with `async_write(slice<const byte>)` alone has the `async_` members and `copy_from`, through the value; the
  text and the byte forms on the calling thread call `D`'s own `write`, so such a class does not compile them.
- The text and the byte forms of `write` convert the data to its bytes where it lies and call `D`'s own `write`
  directly: no value is made for a write of a few nanoseconds. The `async_` forms and `copy_from` go through a value
  of this object, as [mixin::reader](../reader/README.md) makes it: a handle's state, or a plain class bound for the
  call; the `async_` forms of a plain class hold the object by reference, the caller keeps it alive until the task
  is done, and keep the text for the task's life, a text of the library by its owner, any other copied on entry.
- A class that defines `write` hides the provider's overloads of the name, as C++ hides a base's name, and brings them
  back by using-declarations, as every writer of the library does:
  `using mixin::writer<file>::write;` and `using mixin::writer<file>::async_write;`.
- Each member comes in two forms and takes the constness of `D`'s primitive: the `const` form exists on a handle
  (`io::file`, `io::buffer`, `io::buffered_writer`, `net::connection`, `net::http::response_writer`,
  `net::sftp::file`) and on a class whose `write` is `const`, the non-`const` form on every mutable object. A
  `const` handle writes text and copies through the provider as through its own `write`; a `const` plain stream
  whose `write` is not `const` (`multi_writer`, an encoder, a compressor, `io::stdout`) has none of the members,
  and such a class never ties with the provider's `const` form on a mutable object. The `const` form calls
  through the `const` object only: the class's `const` `write` where it has two.
- The overloads of `write` and `async_write` for one byte are templates that take exactly a `byte`.
- The provider has no state and nothing virtual; its default constructor is public, its copy constructor and
  assignment protected, so that nothing takes it by value.
- The members that write on the calling thread and the `async_` forms for text are not declared noexcept. The
  `async_` form for one byte and `async_copy_from` are, for every `D` but a handle of the library that can be empty
  (below); what the `async_` members' work throws is the task's, rethrown by its `co_await`.
- On an empty handle of the library — a default-constructed `file`, `pty` or `buffered_writer` of io,
  [net::connection](../../../net/connection/README.md), [net::sftp::file](../../../net/sftp/file/README.md), an
  encoder of encoding ([base64::encoder](../../../encoding/base64-encoder/README.md) and the others,
  [hex::dumper](../../../encoding/hex-dumper/README.md)), [crypto::age::writer](../../../crypto/age-writer/README.md)
  — every member throws `std::logic_error` at the call, before a value or a task is made, as the class's own
  operations do; a [serial_port](../../serial_port/README.md) of nothing writes as a closed port, `errc::closed`.
- **The families it looks at.** None: it calls the class's own members by name, whatever else the class declares.

## How it works

- [write](write.md) of a text or a byte gives `D`'s `write` the bytes where they lie, a span of the text or of the
  byte: no value made, no copy, no allocation.
- `async_write` of a text keeps the bytes for the task's life: a text of the library (a `string`, a text slice) by
  its owner, with no copy; any other (a literal, a `std::string_view`, a C string) copied at the call into a managed
  object the task holds. The task is `D`'s `async_write`, or, where `D` has `write` alone, the write on the
  [blocking pool](../../../async/spawn_blocking.md).
- [copy_from](copy_from.md) is [io::copy](../../copy.md) into a value of this object.

## Template parameters

| Parameter | Description |
|---|---|
| `D` | The class that derives the provider and names itself as the argument. It declares `family::writer` and has `write(span<const byte>)`, `async_write(slice<const byte>)`, or both; the text and the byte forms on the calling thread need `write`. |

## Member functions

| Function | Description |
|---|---|
| `(constructor)` | public and default; the copy constructor and the assignment protected |

#### Writing

| Function | Description |
|---|---|
| [write, async_write](write.md) | writes text or one byte |

#### Copying

| Function | Description |
|---|---|
| [copy_from, async_copy_from](copy_from.md) | writes everything a reader gives, to its end |

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

// A writer of its own: the line, write of bytes alone, the rest from the provider
class shouting : public io::mixin::writer<shouting> {
public:
    using families = sgcl::families<io::family::writer>;

    using io::mixin::writer<shouting>::write;  // the provider's overloads, hidden by the one below

    size_t write(span<const byte> b) {
        for (byte c : b) {
            char ch = char(c);
            print("{}", ch >= 'a' && ch <= 'z' ? char(ch - 'a' + 'A') : ch);
        }
        return b.size();
    }
};

int main() {
    shouting out;
    out.write("hello, ");
    out.write(string("mixin"));
    out.write(byte('\n'));
    out.copy_from(io::buffer("and a copy\n"));
}
```

Output:

```text
HELLO, MIXIN
AND A COPY
```

## See also

- [family::writer](../../family/writer.md): what `D` declares and has, and what the functions of io take
- [io::writer](../../writer/README.md): the same forms as members of the value
- [mixin::reader](../reader/README.md): the same for a reader
- [req::declares](../../../core/req/declares.md): how a function takes a member and a test checks one
- [the mixins of io](../README.md)
