[sgcl](../../README.md) › [compress](../README.md) › [zip](../zip.md) › [writer](README.md)

# sgcl::compress::zip::writer::create, async_create

```cpp
expected<io::writer, error> create(const string& name) const;                // (1)
expected<io::writer, error> create(const entry& e) const;                    // (2)
async::task<expected<io::writer, error>> async_create(string name) const;    // (3)
async::task<expected<io::writer, error>> async_create(entry e) const;        // (4)
```

Ends the current entry and starts a new one: writes its local header and gives an [io writer](../../io/writer/README.md) of
its data, compressed by the entry's method, its sizes and CRC-32 written after it in a data descriptor; a directory
has no data and no descriptor, its local header holding its sizes and CRC-32, 0. The next
`create`, `add` or `close` ends it; the entry writer's own `close()` does too, and may be left out. A write to an
entry that was ended is `io::errc::closed`, an error of that write alone: the writer keeps nothing of it.

1. An entry of the name of the [options](../zip-options.md)' method (deflate unless the writer was told another), modified
   now, mode 0644; a name ending in `/` is a directory, stored, mode 0755.
2. With the method, the time, the mode and the comment of `e` (its sizes and CRC-32 are the writer's to fill; its
   `encryption` is not read: a writer with a password encrypts every entry but a directory).
3. Returns a task that does (1), the name kept in its frame.
4. Returns a task that does (2).

- (3–4) The entry's local header waits for its first bytes, its data or its descriptor, and goes out in one write
  with them.
- (1–4) An error is the entry's own (a name or a comment too long or not UTF-8, a name that leaves the directory, a
  method not written, Deflate64 among them, an encryption the writer does not write) or a create after the close,
  and is kept as the writer's first error; once an error is kept, `create` gives an entry writer whose writes give
  it, so a program that writes freely and checks at the close finds it there
  ([the error discipline](../family/archive_writer.md#contract) of the writers of an archive).

## Parameters

| Parameter | Description |
|---|---|
| `name` | the entry's name, UTF-8, `/` between the parts, inside the directory it is extracted to (no leading `/`, no `..` above the start, no `\`) |
| `e` | the entry: its name, method, time, mode, comment |

## Return value

The writer of the entry's data, or the [error](../error/README.md): `method::deflate64` (`errc::unsupported`, "only store
and deflate are written"), a name or a comment past 65 535 bytes or not UTF-8 (`errc::invalid_argument`), a name
that is absolute, climbs above the start with `..`, holds a `\` or a NUL, or goes through a symbolic link of the
archive written before it or after it (`t/f` and a link `t`), which [extract](../zip-extract.md) refuses
(`errc::invalid_argument`), a create after the close (`errc::io` with the io error `io::errc::closed`), a failure of
`out`.

## Complexity

Constant, and the end of the current entry.

## Exceptions

- (1–4) `std::logic_error` when the writer is an empty handle (default-constructed), at the call: (3–4) before
  their task is made.
- (1–2) What the `write` of `out` throws.
- (3–4) Nothing else: the task carries what it throws.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer archive;
    compress::zip::writer w(archive);
    io::writer log = *w.create("app.log");
    log.write("started\n");
    log.write("stopped\n");
    io::writer photo = *w.create({.name = "photo.jpg", .method = compress::zip::method::store});
    photo.write(vector<byte>(100, byte(0xff)));
    if (auto done = w.close(); !done) println("{}", done.error().message());

    for (auto& e : compress::zip::archive::from(archive.data())->entries()) {
        println("{}: {} bytes, method {}", e.name, e.size, int(e.method));
    }
}
```

Output:

```text
app.log: 16 bytes, method 8
photo.jpg: 100 bytes, method 0
```

## See also

- [add](add.md): a whole entry at once
- [tar::entry](../tar-entry/README.md), [zip::entry](../zip-entry/README.md)
- [sgcl::compress::zip::writer](README.md)
