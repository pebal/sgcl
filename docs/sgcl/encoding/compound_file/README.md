[sgcl](../../README.md) › [encoding](../README.md)

# sgcl::encoding::compound_file

```cpp
#include <sgcl/encoding/compound_file.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    class compound_file;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::encoding::compound_file` is a Compound File Binary file read ([MS-CFB], "OLE2"): a file system inside one
file, storages (directories) and streams (files) in sectors that a table chains. Excel's `.xls`, Word's `.doc`,
PowerPoint's `.ppt` and Outlook's `.msg` are such files, and so is the container of a password-protected Office
document, whose `EncryptionInfo` and `EncryptedPackage` streams [office](../../office/README.md) reads. Versions 3
(512-byte sectors) and 4 (4096-byte sectors) are read. The directory is read when the file is opened:
[entries](entries.md) lists every storage and stream, [find](find.md) one by its path; a stream's bytes are read
when they are asked for, whole ([stream](stream.md)) or as a reader ([open_stream](open_stream.md)). Python's
olefile reads the same files; Go's standard library has no reader.
[compound_file_writer](../compound_file_writer/README.md) writes them.

## Rules

- A handle of one word: a copy shares the file, and a reader of [open_stream](open_stream.md) holds it.
- A path is the names of the storages and of the entry joined by `/`, a character no name holds:
  `"\x06DataSpaces/Version"`. Names compare as the format compares them, without case: each UTF-16 unit by
  Unicode's simple uppercase mapping, so `"workbook"` finds `Workbook`.
- The bytes given to [read](read.md) are kept by the compound file, shared where an object of the bytes family holds
  them (a `vector<byte>`, a slice), copied once from a span, which has no owner; nothing is left for the caller to
  keep. The file given to [open](open.md) stays the caller's, kept open while streams are read. [load](load.md) reads
  the file into memory of its own.
- A file is never changed: there is no writing back. [compound_file_writer](../compound_file_writer/README.md)
  makes a new one.

## How it works

Opening checks the header's fields — the signature, the byte order, version 3 with 512-byte sectors or version 4
with 4096-byte ones, mini sectors of 64 bytes, the mini stream's cutoff of 4096 bytes — then finds the allocation
table's sectors through the header's 109 entries and the chain of the DIFAT (each DIFAT sector read once, at most as
many as the header counts), and reads the table for the sectors the file holds, 4 bytes a sector, which it keeps.
Every chain — the directory, the mini table, the mini stream, each stream — is walked once with one bit a sector: a
sector in two chains, or a chain that comes back to itself, is refused (`errc::syntax`), and a sector past the end of
the file is `errc::unexpected_end`, as is a sector of the tables (the FAT, the DIFAT, the directory, the mini FAT)
the file ends inside. A stream's chain holds at least its size (a longer one is allowed, as [MS-CFB]
2.7 says); a stream under 4096 bytes lies in the mini stream in sectors of 64 bytes; version 3 ignores the high word
of a size (2.6.3). A size, version 4's 64 bits included, is compared with the file's bytes and with its chain's bytes
before anything is computed from it: a size past them is `errc::unexpected_end`, and so is a stream, or the mini
stream, whose bytes up to its size the file does not hold; the file may end inside a stream's last sector past its
size, in the padding no reader reads. No byte a program reads is made up: a file given to [open](open.md) that shrinks
afterwards fails the read that reaches past its end.

The directory's trees are walked with a stack of their own, never by recursion, with one bit an entry: an entry
reached twice (a cycle, an entry of two storages) is refused. Each name is checked — UTF-16 with its terminator, no
NUL, `/`, `\`, `:` or `!`, no lone surrogate — and joined to its storage's path; the paths' text together is held to
four times the directory's bytes and 64 KiB (deeper nesting is `errc::limit_exceeded`), and the entries to
[limits](../compound_file_limits.md)`::max_entries`. The entries are sorted once in the format's order, two equal
names in one storage refused, so [find](find.md) is a binary search.

Opening costs a walk of the file's sectors and a sort of the entries; its memory is the allocation table, 4 bytes a
sector, and about 300 bytes an entry, kept while the compound file lives (the entries while a slice of
[entries](entries.md) holds them too), and a bit a sector more while it opens.
What it keeps — the allocation tables, the mini stream's sectors, the entries and their streams' records — is managed
memory, so a file let go of is counted by the collector's trigger. A file given to [open](open.md) is read in runs of
sectors that follow each other, one read a run. [stream](stream.md) makes one copy of a stream's bytes;
[open_stream](open_stream.md) reads a few sectors at a time into the caller's buffer, which suits a large stream.

## Member types

| Type | Definition |
|---|---|
| [entry](../compound_file-entry.md) | a storage or a stream: its path, whether it is a storage, a stream's size |
| `limits` | [compound_file_limits](../compound_file_limits.md) |
| `error` | [encoding::error](../error/README.md) |

## Member functions

| Function | Description |
|---|---|
| [read](read.md) | a file in memory (static) |
| [open](open.md) | a file open for reading, its streams read when asked (static) |
| [load](load.md) | a file by its path, read into memory whole (static) |

#### Lookup

| Function | Description |
|---|---|
| [entries](entries.md) | every storage and stream, in the format's order |
| [find](find.md) | the entry of a path |

#### Operations

| Function | Description |
|---|---|
| [stream](stream.md) | a stream's bytes, whole |
| [open_stream](open_stream.md) | a reader of a stream's bytes, a few sectors at a time |

## Complexity

Opening: linear in the file's sectors, and n log n in its n entries. [entries](entries.md): constant;
[find](find.md): logarithmic in the entries; [stream](stream.md): linear in the stream's bytes.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::compound_file_writer w;
    w.add_stream("Book", vector<byte>(5000));
    w.add_stream("Info/Title", vector<byte>(from_range, string("Quarterly report").as_span()));
    vector<byte> bytes = w.to_bytes().value();

    auto file = encoding::compound_file::read(bytes).value();
    for (const auto& e : file.entries()) {
        println("{} {} {}", e.path, e.storage ? "storage" : "stream", e.size);
    }
    println(string(file.stream("info/title").value()));
}
```

Output:

```text
Book stream 5000
Info storage 0
Info/Title stream 16
Quarterly report
```

## See also

- [compound_file_writer](../compound_file_writer/README.md): the other way
- [office::decrypt_package](../../office/decrypt_package.md): the encrypted Office document such a file holds
- [sgcl::encoding](../README.md)
