[sgcl](../../README.md) › [compress](../README.md) › [zip](../zip.md) › [writer](README.md)

# sgcl::compress::zip::writer::add, async_add

```cpp
expected<void, error> add(const string& name, span<const byte> data) const;                 // (1)
async::task<expected<void, error>> async_add(string name, slice<const byte> data) const;    // (2)
```

Writes a whole entry: a [create](create.md) of the name (of the [options](../zip-options.md)' method, deflate unless
told; stored when the data is empty, as Info-ZIP and 7-Zip store it; modified now), its data, and its end. A name
ending in `/` is a directory, which takes no data: data given with it is `errc::invalid_argument`, kept as the
writer's first error, as the other writers of an archive answer it. A `vector<byte>` passes as it is, a string as its
bytes, `text.as_span()`. An empty entry not encrypted has its CRC-32 and sizes, 0, in its local header and no data
descriptor after it, as a directory has.

1. Blocks the calling thread for the writes of `out`; `data` is a view, read before the call returns.
2. Returns a task that does the same and gives the worker back while `out` writes. The bytes are read when the task
   runs: `data`, a slice with its owner, keeps them alive until the task is done.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the entry's name, UTF-8, `/` between the parts, inside the directory it is extracted to (no leading `/`, no `..` above the start, no `\`) |
| `data` | the entry's data |

## Return value

Nothing, or the writer's [error](../error/README.md), kept as its first: what `create` refuses (a name too long or not
UTF-8, a name that leaves the directory or goes through a symbolic link of the archive, written before it or after
it), data for a directory (`errc::invalid_argument`), an add after the close (`errc::io` with the io error
`io::errc::closed`), a failure of `out`, or the error kept from before.

## Complexity

Linear in the size of `data`.

## Exceptions

- (1–2) `std::logic_error` when the writer is an empty handle (default-constructed), at the call: (2) before its task
  is made.
- (1) What the `write` of `out` throws.
- (2) Nothing else: the task carries what it throws.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

async::task<> pack(io::buffer archive) {
    compress::zip::writer w(archive);
    co_await w.async_add("a.txt", string("first\n"));
    co_await w.async_add("b.txt", string("second\n"));
    auto done = co_await w.async_close();
    println("{}", done.has_value());
}

int main() {
    io::buffer archive;
    async::spawn(pack(archive)).wait();
    auto a = compress::zip::archive::from(archive.data());
    for (auto& e : a->entries()) {
        print("{}: {}", e.name, string(slice<const byte>(*a->read(e))));
    }
}
```

Output:

```text
true
a.txt: first
b.txt: second
```

## See also

- [create](create.md): an entry written as a stream
- [add_file](add_file.md): a file as an entry
- [sgcl::compress::zip::writer](README.md)
