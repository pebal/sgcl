[sgcl](../../README.md) › [compress](../README.md) › [family](README.md)

# sgcl::compress::family::archive_writer

```cpp
#include <sgcl/compress/family.h>   // or <sgcl/compress.h>

namespace sgcl::compress::family {
    struct archive_writer;  // add(name, data), add_file(path), close() -> expected<void, error>,
                            // async_add, async_add_file, async_close, is_closed(), last_error()
}
```

The family of the writers of an archive: whatever writes an archive entry after entry — a whole entry of bytes in
memory, a file of the disk — keeps its first error, ends the archive at its close, has each of the three in a task's
form, and declares the family in one line. Its members are [zip::writer](../zip-writer/README.md),
[sevenzip::writer](../sevenzip-writer/README.md) and [tar::writer](../tar-writer/README.md), which have one shape,
zip's: a function over the family adds, ends and checks any of them in the same calls, in a thread or in a task. An
entry written as a stream is each format's own: zip's and 7z's `create` give an [io::writer](../../io/writer/README.md)
of its data, tar's `write_header` and `write` need its size first. The family is static: its operations are called
per entry, and every member is the library's or the program's own class, which a function takes whole and calls
through its own type.

## Contract

What a function over `req::declares<compress::family::archive_writer> auto&` may call: the six operations on an
object it may change, `is_closed` and `last_error` on a `const` one.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `add(name, data)` | `add(const string&, span<const byte>)`, exactly `expected<void, compress::error>` | one entry of the bytes, read before the call returns; a name ending in `/` a directory, data for which is refused (`errc::invalid_argument`) | required | linear in the data |
| `add_file(path)` | `add_file(string_view)`, exactly `expected<void, compress::error>` | the regular file at a path as one entry, named by its last element, read a block at a time; a path that does not open or is no regular file is the [error](../error/README.md) of that call alone, nothing kept | required | linear in the file |
| `close()` | `close()`, exactly `expected<void, compress::error>` | the archive ended — zip's central directory, 7z's last folder and header, tar's two blocks of zeros — its output left open; the first error kept, of any call before | required | the member's: linear in the entries, and 7z's last folder |
| `is_closed()` | `is_closed() const`, exactly `bool` | whether `close()` ran, whatever it gave | required | constant |
| `last_error()` | `last_error() const`, convertible to `optional<compress::error>` | the first error the writer gave, kept; none while nothing failed | required | constant |
| `async_add(name, data)` | `async_add(string, slice<const byte>)`, exactly `async::task<expected<void, compress::error>>` | a task that does `add`, the name and the bytes, with their owner, kept in its frame | required | as `add` |
| `async_add_file(path)` | `async_add_file(string)`, exactly `async::task<expected<void, compress::error>>` | a task that does `add_file`, the path kept in its frame | required | as `add_file` |
| `async_close()` | `async_close()`, exactly `async::task<expected<void, compress::error>>` | a task that does `close` | required | as `close` |

The contract asks for no `noexcept`. The name given to `add` is a `const string&`, which a member that keeps it takes
as it is (zip's and tar's `const string&`) and one that only reads it as a view (7z's
[string_view](../../core/aliases.md)); the path of `add_file` is only read, the file opened, read and closed by the
call, so it is a `string_view`; a task's form keeps its text and its bytes past the call, so it takes a `string` and
a `slice` by value.

**One error discipline.** A member keeps the first error it gives — a failure of its output, or the caller's own: a
name the format or [extract](../zip-extract.md) would refuse, data for a directory, an operation after the close —
and every `add`, `add_file`, `close` and task form after it returns that error and writes nothing, so an archive is
written freely and checked once, at the close, whose result is that error; `last_error()` shows it. After `close()`
every operation that writes answers `errc::io` with the [io_error](../error/io_error.md) `io::errc::closed`, kept as
the first error where none was. Two failures are not kept, and the archive goes on: a file `add_file` cannot open or
that is no regular file, and a write to an entry that was ended (zip's and 7z's entry writers), which is that write's
own `io::errc::closed`. None of these errors comes from data read, so none has a place: the message is the words
alone.

The forms of `add_file` and `async_add_file` with a name, `create` (zip, 7z), `write_header` and `write` (tar), 7z's
`add_directory` and the forms with an `entry_info`, zip's `set_comment` are each class's own, not the family's.

## Implications

`archive_writer` implies nothing and is implied by nothing. [tar::writer](../tar-writer/README.md) is also an
[io::family::writer](../../io/family/writer.md), the stream of the current entry's data, by its own line; it is no
[io::family::closer](../../io/family/closer.md), whose `close()` gives an `io::error`, where the archive's gives a
`compress::error`.

## Provider

None. What an entry is, how its name is checked and how the archive ends follow the format, so the members share the
shape of a call and not a body; each has its own `add`, `close` and task forms.

## Value

None. The family is static: its operations are called per entry, not per buffer, and nothing in the library keeps a
writer of an archive whose type it does not know.

## The form of a function

- A function over any writer of an archive takes the full class, since it writes,
  `req::declares<compress::family::archive_writer> auto& w`, and calls `w.add(name, data)`, `w.close()`: the class's
  own member runs, a static call, and nothing is made at the call. A coroutine takes the class by value: a copy of
  zip's or tar's handle, the same writer; a 7z writer, which is moved and not copied, moved into the coroutine.
- A test checks membership with `static_assert(req::declares<T, compress::family::archive_writer>)`, and its
  negation for a type outside the family: the writer of a stream ([gzip::writer](../gzip-writer/README.md)), an
  [io::writer](../../io/writer/README.md), an archive to read, a class of the program with the members and no line,
  a class with the line and a `close()` that gives an `io::error`.

## A class of the program

A class joins by the line, `using families = sgcl::families<compress::family::archive_writer>;`, and the eight
members of the contract's shape; every function of the form above takes it then. A class derived from
[zip::writer](../zip-writer/README.md) or [sevenzip::writer](../sevenzip-writer/README.md) inherits the line and the
members, and is a member too; `tar::writer` is `final`. A type the program cannot change joins through one
specialization of `sgcl::family_traits<T>` with its `families` line.

## Satisfied by

- [zip::writer](../zip-writer/README.md), [sevenzip::writer](../sevenzip-writer/README.md),
  [tar::writer](../tar-writer/README.md);
- a class with the line and the eight members;
- a class derived from zip's or 7z's writer.

Not by the writers of one stream (`gzip::writer` and the others, [stream_writer](stream_writer.md)), nor by an
[io::writer](../../io/writer/README.md), nor by the [archives to read](archive.md), nor by a class with the same
members and no line, nor by one whose `close()` gives an `io::error`.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

// Any archive writer: a directory, a file, the end, and what each answered
void pack(req::declares<compress::family::archive_writer> auto& w, const string& name) {
    auto dir = w.add("logs/", {});
    auto file = w.add(name, string("remember the milk\n").as_span());
    auto done = w.close();
    println("{} {} {} {}", dir.has_value(), file.has_value(), done.has_value(), w.is_closed());
}

// A writer of the program's: it prints what it is given and writes nothing
struct listing {
    using families = sgcl::families<compress::family::archive_writer>;
    bool closed = false;
    optional<compress::error> first;

    expected<void, compress::error> add(const string& name, span<const byte> data) {
        println("{}: {} bytes", name, data.size());
        return {};
    }
    expected<void, compress::error> add_file(string_view path) {
        return add(string(path), {});
    }
    expected<void, compress::error> close() {
        closed = true;
        return {};
    }
    bool is_closed() const { return closed; }
    const optional<compress::error>& last_error() const { return first; }
    async::task<expected<void, compress::error>> async_add(string name, slice<const byte> data) {
        co_return add(name, data);
    }
    async::task<expected<void, compress::error>> async_add_file(string path) {
        co_return add_file(path);
    }
    async::task<expected<void, compress::error>> async_close() {
        co_return close();
    }
};

int main() {
    io::buffer zipped;
    compress::zip::writer z(zipped);
    pack(z, "notes.txt");

    io::buffer tarred;
    compress::tar::writer t(tarred);
    pack(t, "../notes.txt");  // a name extract would refuse
    println("{}", t.last_error()->message());

    listing l;
    pack(l, "notes.txt");
    println("{} {}", req::declares<compress::sevenzip::writer, compress::family::archive_writer>,
            req::declares<compress::gzip::writer, compress::family::archive_writer>);
}
```

Output:

```text
true true true true
true false false true
tar: entry ../notes.txt: a name or a link that leaves the directory (absolute, a '..' above the start, a '\')
logs/: 0 bytes
notes.txt: 18 bytes
true true true true
true false
```

## See also

- [The families of compress](README.md)
- [zip::writer](../zip-writer/README.md), [sevenzip::writer](../sevenzip-writer/README.md),
  [tar::writer](../tar-writer/README.md): the members
- [archive](archive.md): the archives to read
- [req::declares](../../core/req/declares.md)
