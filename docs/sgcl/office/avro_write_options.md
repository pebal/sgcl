[sgcl](../README.md) › [office](README.md)

# sgcl::office::avro_write_options

```cpp
#include <sgcl/office/avro_file.h>   // or <sgcl/office.h>

namespace sgcl::office {
    struct avro_write_options {
        avro_codec codec = avro_codec::deflate;
        int level = 0;
        uint64_t block_bytes = uint64_t(64) << 10;
        sorted_map<string, vector<byte>> metadata;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::office::avro_write_options` is how an [avro_file_writer](avro_file_writer/README.md) writes: the blocks'
codec and its level, how many bytes of records go into a block, and more of the header's metadata. A fields struct:
`{.codec = avro_codec::zstd, .level = 9}`.

## Member objects

| Object | Description |
|---|---|
| `codec` | the blocks' [codec](avro_codec.md); `deflate` |
| `level` | the codec's level; 0: its default |
| `block_bytes` | the bytes of records gathered into a block before it is compressed and written; 64 KiB. A larger block compresses better and holds more in memory, writing and reading |
| `metadata` | more of the header's metadata, by name; a name starting `avro.` is the format's own and refused |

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

    io::buffer file;
    office::avro_write_options o{.codec = office::avro_codec::xz,
                                 .metadata = {{"origin", vector<byte>(3, byte{'x'})}}};
    auto w = office::avro_file_writer::create(file, schema, o).value();
    w.write(user{"Ann", 1, nullopt});
    if (auto done = w.close(); !done) println("{}", done.error().message());
    auto r = office::avro_file_reader::open(file).value();
    for (const auto& [name, value] : r.metadata()) {
        println("{} ({} bytes)", name, value.size());
    }
}
```

Output:

```text
avro.codec (2 bytes)
avro.schema (144 bytes)
origin (3 bytes)
```

## See also

- [avro_file_writer::create](avro_file_writer/create.md)
- [sgcl::office](README.md)
