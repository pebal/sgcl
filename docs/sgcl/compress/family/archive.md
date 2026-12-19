[sgcl](../../README.md) › [compress](../README.md) › [family](README.md)

# sgcl::compress::family::archive

```cpp
#include <sgcl/compress/family.h>   // or <sgcl/compress.h>

namespace sgcl::compress::family {
    struct archive;  // static open(path), static from(bytes) -> expected<T, error>, entries(),
                     // find(name), reader(name) -> expected<io::reader, error>,
                     // read(name) -> expected<vector<byte>, error>
}
```

The family of the archives to read: whatever opens an archive from a path or from bytes in memory, reads its
directory then, and gives its entries in any order, a stream of one or the whole of its data, and declares the
family in one line. Its members are [zip::archive](../zip-archive/README.md) and
[sevenzip::archive](../sevenzip-archive/README.md). It is Go's `zip.Reader`, asked for statically. The family is
static: a function over it takes the full class and calls its operations through its own type.

## Contract

What a function over `const req::declares<compress::family::archive> auto&` may call, `open` and `from` on the
class.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `open(path)` | `static open(const string&)`, exactly `expected<T, compress::error>` | the archive of the file at a path, its directory read, the file opened and kept by the archive, and the path with it; the [error](../error/README.md) of a file that is no archive of the format | required | the member's: linear in the directory |
| `from(data)` | `static from(…)` taking a `const slice<const byte>&`, exactly `expected<T, compress::error>` | the same for an archive in memory, its bytes kept | required | as `open` |
| `entries()` | `entries() const` | every entry, in the directory's order; each member's own `entry`, whose `name` and `size` both have | required | constant |
| `find(name)` | `find(string_view) const` | the first entry of a name, none when there is none | required | the member's |
| `reader(name)` | `reader(string_view) const`, exactly `expected<io::reader, compress::error>` | an [io::reader](../../io/reader/README.md) of the entry's data, decompressed and checked; the error of a name the archive does not hold | required | as `find`; the data is decoded as it is read |
| `read(name)` | `read(string_view) const`, exactly `expected<vector<byte>, compress::error>` | the entry's data whole, checked against the default [limits](../limits.md) | required | linear in the entry's data |

The contract asks for no `noexcept`. An entry's name is only read, so the lookups take a
[string_view](../../core/aliases.md): a string or a piece of one, a `std::string`, a literal, read where it lies. The
path is kept, the archive holding the file it opened and the file its name, so `open` takes a `const string&`: a
string passes as it is, a literal or a `std::string` as a string made once at the call. The library's members take
the bytes of `from` as a member of [family::bytes](../../core/family/bytes.md), a slice among them, kept with its
owner, or as a span, copied once ([zip's](../zip-archive/from.md)); a function over the family passes a slice.

`open` from an [io::random_source](../../io/random_source/README.md) and with options, `read` of an entry and with
limits, the forms for a task, `close`, zip's `comment` and 7z's `walk` are each class's own, not the family's.

## Implications

`archive` implies nothing and is implied by nothing.

## Provider

None. The directory of an archive, its methods and how an entry is found follow the format, so the members share the
shape of a call and not a body; a missing name's error names the format ("zip: no entry", "7z: no entry").

## Value

None. Nothing in the library keeps an archive whose type it does not know.

## The form of a function

- A function over any archive takes the full class, `const req::declares<compress::family::archive> auto& a`, and
  calls `a.read(name)`: the class's own member runs, a static call, and nothing is made at the call. A task takes
  it by value, a copy of the handle, which shares the directory and the source; a function that makes one takes the
  class as a template parameter, `template<class A> requires req::declares<A, compress::family::archive>`, and
  calls `A::open(path)`.
- A test checks membership with `static_assert(req::declares<T, compress::family::archive>)`, and its negation
  for a type outside the family: [tar::reader](../tar-reader/README.md), a writer of an archive, a class of the
  program with the six members and no line.

## A class of the program

A class joins by the line, `using families = sgcl::families<compress::family::archive>;`, and the six members of the
contract's shape; every function of the form above takes it then. A class derived from a member inherits the line
and is no member: its `open` and `from` give the base's class.

## Satisfied by

- [zip::archive](../zip-archive/README.md), [sevenzip::archive](../sevenzip-archive/README.md);
- a class with the line and the six members.

Not by [tar::reader](../tar-reader/README.md), a stream of entries with no directory, no `find` and no read of an
entry by name; nor by the [writers of an archive](archive_writer.md); nor by a class derived from an archive; nor
by a class with the same members and no line.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

// Any archive to read: one entry's text, or what is wrong
string text_of(const req::declares<compress::family::archive> auto& a, const string& name) {
    auto data = a.read(name);
    return data ? string(slice<const byte>(*data)) : data.error().message();
}

int main() {
    io::buffer zipped;
    compress::zip::writer z(zipped);
    z.add("hello.txt", string("hello from zip").as_span());
    if (auto done = z.close(); !done) println("{}", done.error().message());
    io::buffer packed;
    compress::sevenzip::writer w(packed);
    w.add("hello.txt", string("hello from 7z").as_span());
    if (auto done = w.close(); !done) println("{}", done.error().message());

    auto zip = compress::zip::archive::from(zipped.data());
    auto sz = compress::sevenzip::archive::from(packed.data());
    println("{}", text_of(*zip, "hello.txt"));
    println("{}", text_of(*sz, "hello.txt"));
    println("{}", text_of(*sz, "missing.txt"));
    println("{} {}", req::declares<compress::tar::reader, compress::family::archive>,
            req::declares<compress::zip::writer, compress::family::archive>);
}
```

Output:

```text
hello from zip
hello from 7z
7z: no entry missing.txt
false false
```

## See also

- [The families of compress](README.md)
- [zip::archive](../zip-archive/README.md), [sevenzip::archive](../sevenzip-archive/README.md): the members
- [archive_writer](archive_writer.md): the writers of an archive
- [req::declares](../../core/req/declares.md)
