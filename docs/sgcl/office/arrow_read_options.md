[sgcl](../README.md) › [office](README.md)

# sgcl::office::arrow_read_options

```cpp
#include <sgcl/office/arrow.h>   // or <sgcl/office.h>

namespace sgcl::office {
    struct arrow_read_options {
        uint64_t max_metadata = uint64_t(64) << 20;
        uint64_t max_body = uint64_t(1) << 34;
        uint32_t max_ratio = uint32_t(1) << 15;
        uint32_t max_depth = 64;
        bool validate_offsets = true;
    };
}
```

`sgcl::office::arrow_read_options` is what an [arrow_reader](arrow_reader/README.md) accepts: the bounds of a
message and of what its compressed buffers may make, the depth of nested types, and whether a column's offsets are
checked whole when it is taken. A fields struct: `{.max_ratio = 1000}`.

## Rules

- Plain data: it holds no pointer and lives anywhere.
- A bound passed is the error `limit_exceeded`, before anything is allocated for it: the lengths a message's
  buffers declare are added up before any is decompressed.

## Member objects

| Object | Description |
|---|---|
| `max_metadata` | a message's metadata (its FlatBuffer); 64 MiB |
| `max_body` | a message's body, and its buffers decompressed, all together; 2^34 (2^31 values, the length the format asks every reader to take, of 8 bytes) |
| `max_ratio` | a message's buffers decompressed, all together, over the message's bytes (its metadata and body), 64 KiB a message at least; 2^15, what a Zstandard frame can make of its bytes at most. pyarrow's batches of zeros or nulls come close (32 388 times at 64 Mi rows); LZ4 frames make at most about 255 times. Lower it to hold untrusted input tighter |
| `max_depth` | types nested in one another; 64 |
| `validate_offsets` | a column's offsets checked never decreasing when it is taken; `true`. `false`: not, and [text, bytes](arrow_column/text.md) and [range](arrow_column/range.md) give a value whose offsets decrease empty, while [texts, binaries](arrow_column/texts.md) check them whole; a dictionary's delta is appended alike. The first and last offsets are checked either way, a list view's null rows neither way (any offset and size: [range](arrow_column/range.md) gives one that leaves the child none, `{0, 0}`) |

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

    office::arrow_read_options unchecked{.validate_offsets = false};
    auto reader = office::arrow_reader::from_bytes(file.data(), unchecked).value();
    println(reader.batch(1)->column("station")->text(2));
}
```

Output:

```text
Lima
```

## See also

- [arrow_reader](arrow_reader/README.md)
- [sgcl::office](README.md)
