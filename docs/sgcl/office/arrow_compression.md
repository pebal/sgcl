[sgcl](../README.md) › [office](README.md)

# sgcl::office::arrow_compression

```cpp
#include <sgcl/office/arrow.h>   // or <sgcl/office.h>

namespace sgcl::office {
    enum class arrow_compression : uint8_t {
        none,
        lz4_frame,
        zstd
    };
}
```

How an [arrow_writer](arrow_writer/README.md) compresses the buffers of a batch's body, an
[arrow_write_options](arrow_write_options.md)'s `compression` (the format's body compression: each buffer with its
uncompressed length before it). A reader takes both codecs whatever the writer chose.

| Value | Description |
|---|---|
| `none` | the buffers as they are: a reader of a file views them in place |
| `lz4_frame` | each buffer an LZ4 frame ([compress::lz4](../compress/lz4/README.md)) |
| `zstd` | each buffer a Zstandard frame ([compress::zstd](../compress/zstd/README.md)) |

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

    for (auto c : {office::arrow_compression::none, office::arrow_compression::zstd}) {
        io::buffer file;
        auto w = office::arrow_writer::create(file, batch.schema(), {.compression = c}).value();
        w.write(batch);
        if (auto done = w.close(); !done) println("{}", done.error().message());
        println(office::arrow_reader::from_bytes(file.data())->batch(0)->column(0)->text(2));
    }
}
```

Output:

```text
Lima
Lima
```

## See also

- [arrow_write_options](arrow_write_options.md)
- [sgcl::office](README.md)
