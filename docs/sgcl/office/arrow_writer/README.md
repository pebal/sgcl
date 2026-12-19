[sgcl](../../README.md) › [office](../README.md)

# sgcl::office::arrow_writer

```cpp
#include <sgcl/office/arrow.h>   // or <sgcl/office.h>

namespace sgcl::office {
    class arrow_writer;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::office::arrow_writer` writes Apache Arrow's IPC, the file format (Feather v2) or the stream format, batch by
batch: the schema first, then each [record_batch](../record_batch/README.md) (its dictionaries before it, when they
changed), then the end — for a file, the footer of blocks. The buffers are 64-byte aligned and, when asked,
compressed with LZ4 frames or Zstandard. pyarrow, pandas and Polars read what it writes.

## Rules

- A handle of one word: a copy shares the writer.
- **The empty handle.** A default-constructed writer holds none: every operation throws `std::logic_error`
  ("sgcl::office::arrow_writer: an operation on an empty handle (default-constructed)") at the call; [write](write.md)
  of an empty [record_batch](../record_batch/README.md) throws the batch's and writes nothing. A moved-from writer is
  the same writer, a move of the word being a copy; a writer is given to an empty one by an assignment.
- Every batch is of the writer's schema.
- A failure of the output is kept: the writes after it and [close](close.md) give it. A writer not closed leaves a
  file no reader opens (the file format) or a stream without its end marker.

## How it works

Each batch is written as it comes: its buffers put after its header into the output, compressed one by one when
asked; nothing of it is kept after the call. A file keeps the place and size of each message (24 bytes a batch) for
its footer, written by [close](close.md), in managed memory, so a writer let go of is counted by the collector's
trigger. A dictionary is written before the first batch that holds it; in the stream format a changed dictionary is
written again, while the file format has one dictionary an id.

## Member functions

| Function | Description |
|---|---|
| [create](create.md) | a writer of a file, of a stream (static) |

#### Writing

| Function | Description |
|---|---|
| [write](write.md) | a batch |
| [close](close.md) | the end, a file's footer |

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

    auto w = office::arrow_writer::create("readings.feather", batch.schema(),
                                          {.compression = office::arrow_compression::zstd}).value();
    w.write(batch);
    println(w.close().has_value());
    println(office::arrow_reader::open("readings.feather")->batch(0)->rows());
}
```

Output:

```text
true
3
```

## See also

- [arrow_reader](../arrow_reader/README.md)
- [arrow_write_options](../arrow_write_options.md)
- [sgcl::office](../README.md)
