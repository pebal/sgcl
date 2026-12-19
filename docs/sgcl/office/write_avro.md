[sgcl](../README.md) › [office](README.md)

# sgcl::office::write_avro

```cpp
#include <sgcl/office/avro_file.h>   // or <sgcl/office.h>

namespace sgcl::office {
    template<class R>
    expected<void, error> write_avro(const string& path, const R& rows,                             // (1)
                                     const avro_write_options& o = {});
    template<class R, class T>
    expected<void, error> write_avro(const string& path, const R& rows, const mapper_view<T>& v,    // (2)
                                     const avro_write_options& o = {});
}
```

Values of `T` (a vector, a slice, any input range of them) as a container file of `T`'s schema
([avro_schema::of](../encoding/avro_schema/of.md)): [avro_file_writer::create](avro_file_writer/create.md), a
[write](avro_file_writer/write.md) each, [close](avro_file_writer/close.md).

1. Through `T`'s own view: its `describe(field_list&)`.
2. Through the [mapper_view](../core/mapper_view/README.md) given.

## Parameters

| Parameter | Description |
|---|---|
| `path` | the file, made or emptied |
| `rows` | the values |
| `v` | the entries and their names |
| `o` | the codec, the block, the metadata ([avro_write_options](avro_write_options.md)) |

## Return value

Nothing, or the first [error](error/README.md) of the writer.

## Complexity

Linear in the values.

## Exceptions

`std::invalid_argument` for an entry Avro has no type for.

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
    vector<user> users = {{"Ann", 1, nullopt}, {"Bob", 2, nullopt}};
    office::avro_write_options snappy{.codec = office::avro_codec::snappy};
    println(office::write_avro("users.avro", users, snappy).has_value());
    println(office::avro_file_reader::open("users.avro")->schema().full_name());
}
```

Output:

```text
true
user
```

## See also

- [read_avro](read_avro.md)
- [avro_file_writer](avro_file_writer/README.md)
- [sgcl::office](README.md)
