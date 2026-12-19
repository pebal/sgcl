[sgcl](../README.md) › [office](README.md)

# sgcl::office::arrow_write_options

```cpp
#include <sgcl/office/arrow.h>   // or <sgcl/office.h>

namespace sgcl::office {
    struct arrow_write_options {
        bool file = true;
        arrow_compression compression = arrow_compression::none;
        sorted_map<string, string> metadata;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::office::arrow_write_options` is how an [arrow_writer](arrow_writer/README.md) writes: the file format or the
stream format, the body's compression, the schema's custom metadata. A fields struct:
`{.file = false, .compression = arrow_compression::zstd}`.

## Member objects

| Object | Description |
|---|---|
| `file` | the file format (Feather v2: the magic, the stream, a footer of blocks; its batches read by index); `false`: the stream format, read as it comes; `true` |
| `compression` | the body's compression ([arrow_compression](arrow_compression.md)); `none` |
| `metadata` | the schema's custom metadata (`pandas` writes its own there); none |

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

    io::buffer stream;
    office::arrow_write_options o{.file = false, .metadata = {{"source", "station log"}}};
    auto w = office::arrow_writer::create(stream, batch.schema(), o).value();
    w.write(batch);
    if (auto done = w.close(); !done) println("{}", done.error().message());
    auto reader = office::arrow_reader::from_bytes(stream.data()).value();
    println("{} {}", reader.batch_count(), reader.metadata()["source"]);
}
```

Output:

```text
0 station log
```

## See also

- [arrow_writer::create](arrow_writer/create.md)
- [sgcl::office](README.md)
