[sgcl](../../README.md) › [encoding](../README.md)

# sgcl::encoding::compound_file_writer

```cpp
#include <sgcl/encoding/compound_file.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    class compound_file_writer;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::encoding::compound_file_writer` builds a Compound File Binary file ([MS-CFB], "OLE2") in memory and writes
it: storages [added](add_storage.md) by their paths, streams [added](add_stream.md) with their bytes, then the whole
file [written](write.md) to a stream or [made](to_bytes.md) as bytes. It writes version 3, 512-byte sectors, the
version every reader opens, of a file below 2 GB. What it writes Office, olefile and this module's
[compound_file](../compound_file/README.md) read.

## Rules

- A handle of one word: a copy shares the writer, and so does the writer moved from (a move copies the word). None is
  empty: the default constructor makes an empty file, every method working.
- A path is the names of the storages and of the entry joined by `/`; the storages a path names are made as needed.
  A name is 1 to 31 UTF-16 units of UTF-8, without NUL, `\`, `:` or `!`, and names one entry of its storage: names
  compare without case as the format compares them, so `"Data"` and `"DATA"` in one storage are one name, and the
  second is refused.
- Nothing is written until [write](write.md) or [to_bytes](to_bytes.md); both may be called any number of times, and
  the same entries make the same bytes.

## How it works

[add_stream](add_stream.md) takes the stream's vector over, its bytes never copied, and the writer holds every stream
until it dies. Beside the entries the writer keeps an index of their paths, a path in one case or another found once: a
node of an ordered map holding a copy of each path, 64 bytes an entry and, for a path past 22 bytes, a block of its
characters beside it, in plain memory the collector counts when it decides to start a cycle, as it counts its managed
pages. A writer let go of keeps all of it until the collector's sweep.

Writing lays the file out once: the header, the allocation table, the DIFAT (when the table needs more than 109
sectors), the directory, the mini table and the mini stream — the streams under 4096 bytes, in 64-byte sectors — then
the larger streams, each in sectors that follow each other, in the order they were added. Each storage's children are a
balanced binary tree in the format's order of names, every node black; every byte no structure uses is zero, and the
times and class ids are zero, so the bytes depend only on the entries. [write](write.md) streams the file through a
buffer of 64 KiB, a large stream's bytes handed to the writer where they lie; [to_bytes](to_bytes.md) allocates one
buffer of the file's size. A file of 2 GB or more is refused (`errc::limit_exceeded`) before anything is written.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](compound_file_writer.md) | an empty file |

#### Modifiers

| Function | Description |
|---|---|
| [add_storage](add_storage.md) | a storage, the storages of its path made as needed |
| [add_stream](add_stream.md) | a stream of the bytes given, taken over |

#### Output

| Function | Description |
|---|---|
| [write](write.md) | the file into a stream |
| [to_bytes](to_bytes.md) | the file's bytes |

## Complexity

[add_storage](add_storage.md) and [add_stream](add_stream.md): logarithmic in the entries, linear in the path;
[write](write.md) and [to_bytes](to_bytes.md): linear in the file's bytes, and n log n in its n entries.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::compound_file_writer w;
    w.add_storage("Attachments");
    string notes = "bring the slides";
    w.add_stream("Attachments/notes.txt", vector<byte>(from_range, notes.as_span()));
    w.add_stream("Body", vector<byte>(6000));
    auto f = io::create("message.cfb").value();
    println(w.write(f).has_value());
    if (auto done = f.close(); !done) println("{}", done.error().message());

    auto file = encoding::compound_file::load("message.cfb").value();
    for (const auto& e : file.entries()) {
        println("{} {}", e.path, e.size);
    }
}
```

Output:

```text
true
Body 6000
Attachments 0
Attachments/notes.txt 16
```

## See also

- [compound_file](../compound_file/README.md): the other way
- [sgcl::encoding](../README.md)
