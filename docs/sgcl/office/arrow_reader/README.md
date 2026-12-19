[sgcl](../../README.md) › [office](../README.md)

# sgcl::office::arrow_reader

```cpp
#include <sgcl/office/arrow.h>   // or <sgcl/office.h>

namespace sgcl::office {
    class arrow_reader;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::office::arrow_reader` reads Apache Arrow's IPC: the file format (Feather v2, `.arrow`, `.feather`), its
batches by index and viewed where they lie in the mapped file, or the stream format, its batches read as they come.
Every type of the columnar format is read — the string and list views, unions, run-end encoding, dictionaries with
their deltas — and bodies compressed with LZ4 frames or Zstandard. pyarrow, pandas, Polars, DuckDB and Spark write
what it reads.

## Rules

- A handle of one word: a copy shares the reader. The batches it gives hold what their buffers lie in, so they
  outlive it.
- **The empty handle.** A default-constructed reader holds none: every operation throws `std::logic_error`
  ("sgcl::office::arrow_reader: an operation on an empty handle (default-constructed)") at the call,
  [batches](batches.md) too, before it gives a batch. A moved-from reader is the same reader, a move of the word being
  a copy; a reader is given to an empty one by an assignment.
- A file's batches are read by index from any number of threads at once; a stream's are read once, in order, by one
  [batches](batches.md) generator.
- A file is mapped, its pages read when a batch is read; [from_bytes](from_bytes.md) views the bytes given.
- Little-endian files only: a big-endian one is `unsupported`.

## How it works

Every FlatBuffer of the format (the schema, a message's header, the file's footer) is read through a checked reader
whose tables are counted against its size, so no offset in it reads outside it. [open](open.md) and
[from_bytes](from_bytes.md) of a file read its footer and check every block, the dictionaries' and the batches'
(inside the file before the footer, none listed twice or inside another; O(n log n) in the blocks), then read the
dictionaries in the file's order. A batch is its message's buffers viewed in the file (or decompressed into its
own memory), checked as the [record_batch](../record_batch/README.md) says. A compressed buffer is decompressed into
a block of the length it declares; Zstandard's working tables are the thread's, made by its first decompress and
taken again by every buffer after it ([zstd::decompress](../../compress/zstd/decompress.md#how-it-works)), and LZ4's
frames take none, so a batch of many small compressed buffers costs their bytes, not a decoder each. A union of
more than 8 branches gets a map of its type ids to its branches when the schema is read (a pair for each distinct id
of a union whose ids are not 0, 1, ..., none for one whose ids are; 127 at most a union), and a narrower union's row
scans its ids, 8 at most, so a row's branch is found at once whatever the number of branches, and a schema of many
small unions makes no map. A stream reads each message's bytes into
memory of its own as they come, its length trusted only as far as the bytes that arrived. A stream with only
`async_read` is asked at most 32 KiB a read, since each read of it takes a managed block of the request's size
([bounce](../../io/reader/read.md#how-it-works)): a block of 32 KiB at most for each piece the stream gives, so the
blocks grow with the stream, not with a message's length times its pieces. A dictionary's delta is appended in place
to a store with room (doubled when it runs out), so n deltas cost the dictionary's bytes, and the batches read before
it keep seeing the dictionary as it was. What the reader keeps — the schema's indexes, a file's list of blocks, the
dictionaries' stores — is managed memory, so a reader let go of is counted by the collector's trigger.

## Member functions

| Function | Description |
|---|---|
| [open](open.md) | a reader of a file (static) |
| [stream](stream.md) | a reader of a stream (static) |
| [from_bytes](from_bytes.md) | a reader of bytes in memory (static) |

#### Observers

| Function | Description |
|---|---|
| [schema](schema.md) | the fields |
| [metadata](metadata.md) | the schema's custom metadata |
| [batch_count](batch_count.md) | a file's batches |

#### Reading

| Function | Description |
|---|---|
| [batch](batch.md) | a file's batch of an index |
| [batches](batches.md) | every batch in order |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/office.h>

using namespace sgcl;

struct reading {
    string station;
    double celsius = 0;
    optional<int> wind;
    vector<int> hours;

    void describe(field_list& f) {
        f.add("station", station);
        f.add("celsius", celsius);
        f.add("wind", wind);
        f.add("hours", hours);
    }
};

int main() {
    vector<reading> readings = {{"Oslo", -3.5, 4, {6, 12}}, {"Rome", 14.25, nullopt, {}},
                                {"Lima", 19, 11, {9}}};
    auto batch = office::record_batch::of(readings).value();

    io::buffer file;
    auto w = office::arrow_writer::create(file, batch.schema()).value();
    w.write(batch);
    w.write(batch);
    if (auto done = w.close(); !done) println("{}", done.error().message());

    auto reader = office::arrow_reader::from_bytes(file.data()).value();
    for (auto& b : reader.batches()) {
        println("{} rows, first {}", b->rows(), b->column("station")->text(0));
    }
}
```

Output:

```text
3 rows, first Oslo
3 rows, first Oslo
```

## See also

- [arrow_writer](../arrow_writer/README.md)
- [record_batch](../record_batch/README.md), [arrow_column](../arrow_column/README.md)
- [arrow_read_options](../arrow_read_options.md)
- [sgcl::office](../README.md)
