[sgcl](../../README.md) › [office](../README.md) › [arrow_reader](README.md)

# sgcl::office::arrow_reader::from_bytes

```cpp
static expected<arrow_reader, error> from_bytes(const slice<const byte>& data,
                                                const arrow_read_options& o = {});
```

A reader of bytes in memory: the file format or the stream format, told by the magic. The bytes are viewed, never
copied: a slice of managed memory is held by the reader and its batches; a buffer of unmanaged memory is the
caller's to keep while they are used.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the bytes |
| `o` | the bounds of the reading ([arrow_read_options](../arrow_read_options.md)) |

## Return value

The reader, or the [error](../error/README.md): `not_recognized` for bytes of neither format; `corrupt` for a footer,
a schema or a block the format does not allow, a file without its closing magic, blocks listed twice or overlapping;
`unsupported` for a big-endian schema; `limit_exceeded` past the options.

## Complexity

Linear in the footer and the dictionaries' messages; O(n log n) in the blocks.

## Exceptions

None.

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

    println(office::arrow_reader::from_bytes(file.data())->batch_count());
    println(office::arrow_reader::from_bytes(vector<byte>(16)).error().message());
}
```

Output:

```text
2
message: an Arrow stream that does not begin with its schema
```

## See also

- [open](open.md)
- [sgcl::office::arrow_reader](README.md)
