[sgcl](../README.md) › [office](README.md)

# sgcl::office::avro_codec

```cpp
#include <sgcl/office/avro_file.h>   // or <sgcl/office.h>

namespace sgcl::office {
    enum class avro_codec : uint8_t {
        null,
        deflate,
        snappy,
        zstd,
        bzip2,
        xz
    };
}
```

The codec of an Avro container file's blocks, an [avro_write_options](avro_write_options.md)'s `codec`, named in the
file's header as `avro.codec`. A reader takes every one of them whatever the writer chose.

| Value | Description |
|---|---|
| `null` | the records as they are |
| `deflate` | raw DEFLATE ([compress::flate](../compress/flate/README.md)), the format's required codec and the default |
| `snappy` | a Snappy block and the CRC-32 of the records, big-endian ([compress::snappy](../compress/snappy/README.md)) |
| `zstd` | a Zstandard frame ([compress::zstd](../compress/zstd/README.md)) |
| `bzip2` | a bzip2 stream ([compress::bzip2](../compress/bzip2/README.md)) |
| `xz` | an xz stream ([compress::xz](../compress/xz/README.md)) |

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/office.h>

using namespace sgcl;

struct user {
    string name;
    int64_t id = 0;
    optional<string> email;

    void describe(field_list& f) {
        f.add("name", name);
        f.add("id", id);
        f.add("email", email);
    }
};

int main() {
    auto schema = encoding::avro_schema::of<user>();

    for (auto codec : {office::avro_codec::null, office::avro_codec::zstd}) {
        io::buffer file;
        auto w = office::avro_file_writer::create(file, schema, {.codec = codec}).value();
        w.write(user{"Ann", 1, nullopt});
        if (auto done = w.close(); !done) println("{}", done.error().message());
        auto r = office::avro_file_reader::open(file).value();
        println(string(r.metadata()["avro.codec"]));
    }
}
```

Output:

```text
null
zstandard
```

## See also

- [avro_write_options](avro_write_options.md)
- [sgcl::office](README.md)
