[sgcl](../../README.md) › [encoding](../README.md) › [compound_file](README.md)

# sgcl::encoding::compound_file::open

```cpp
static expected<compound_file, error> open(const io::file& file, const limits& l = {});
```

A compound file open for reading: its header, allocation tables and directory read and checked now, a stream's
sectors read from the file when the stream is read. The file is the caller's: the compound file holds it but never
closes it, and it stays open while streams are read.

## How it works

The size of the file is taken once, by its status. Opening reads the header, the DIFAT's sectors, the allocation
table's sectors for the sectors the file holds, the directory and the mini table — each run of sectors that follow
each other in one positioned read — and keeps the table, 4 bytes a sector; nothing of the streams is read. A
stream's sectors are read when it is read, in runs of consecutive sectors, one read a run. Reading the whole file
into memory first is [load](load.md); a file that fits in memory and is read whole anyway is read faster that way.

## Parameters

| Parameter | Description |
|---|---|
| `file` | the file, open for reading |
| `l` | the bounds of the reading ([compound_file_limits](../compound_file_limits.md)) |

## Return value

The compound file, or the [error](../error/README.md): `errc::io` for a file whose status or read fails, the
others as of [read](read.md).

## Complexity

Linear in the file's sectors, and n log n in its n entries.

## Exceptions

`std::logic_error` when `file` is empty (default-constructed).

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::compound_file_writer w;
    w.add_stream("Big", vector<byte>(100000));
    io::write_file("big.cfb", w.to_bytes().value());

    auto f = io::open("big.cfb").value();
    auto file = encoding::compound_file::open(f).value();
    println("{} {}", file.find("Big")->size, file.stream("Big")->size());
    if (auto done = f.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
100000 100000
```

## See also

- [read](read.md): a file in memory
- [load](load.md): a file by its path, read whole
- [sgcl::encoding::compound_file](README.md)
