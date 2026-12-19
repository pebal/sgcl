[sgcl](../../README.md) › [office](../README.md) › [arrow_reader](README.md)

# sgcl::office::arrow_reader::open

```cpp
static expected<arrow_reader, error> open(const string& path, const arrow_read_options& o = {});
```

A reader of a file: the file format, or the stream format written into a file, told by its first bytes. The file is
mapped into memory ([io::map](../../io/map.md)), and the batches view its pages: the mapping lives as long as
the reader or one of its batches.

## Parameters

| Parameter | Description |
|---|---|
| `path` | the file |
| `o` | the bounds of the reading ([arrow_read_options](../arrow_read_options.md)) |

## Return value

The reader, or the [error](../error/README.md): `io` for a file that does not open or map; the errors of
[from_bytes](from_bytes.md).

## Complexity

Linear in the file's footer and its dictionaries' messages; O(n log n) in its blocks.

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

    auto w = office::arrow_writer::create("readings.arrow", batch.schema()).value();
    w.write(batch);
    if (auto done = w.close(); !done) println("{}", done.error().message());
    auto reader = office::arrow_reader::open("readings.arrow").value();
    println("{} {}", reader.batch_count(), reader.batch(0)->rows());
    println(office::arrow_reader::open("none.arrow").error().message());
}
```

Output:

```text
1 3
open none.arrow: No such file or directory
```

## See also

- [from_bytes](from_bytes.md)
- [sgcl::office::arrow_reader](README.md)
