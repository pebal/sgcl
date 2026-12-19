[sgcl](../../README.md) › [office](../README.md) › [avro_file_reader](README.md)

# sgcl::office::avro_file_reader::metadata

```cpp
sorted_map<string, vector<byte>> metadata() const;
```

The header's metadata, by name: the format's own `avro.schema` and `avro.codec` (when written), and the writer's
others.

## Parameters

None.

## Return value

The metadata.

## Complexity

Linear in the metadata.

## Exceptions

`std::logic_error` when the reader is an empty handle (default-constructed).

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
    auto w = office::avro_file_writer::create(file, schema).value();
    w.write(user{"Ann", 1, "ann@example.com"});
    w.write(user{"Bob", 2, nullopt});
    if (auto done = w.close(); !done) println("{}", done.error().message());

    auto metadata = office::avro_file_reader::open(file)->metadata();
    println("{} {}", metadata.size(), string(metadata["avro.codec"]));
}
```

Output:

```text
2 deflate
```

## See also

- [avro_write_options](../avro_write_options.md)
- [sgcl::office::avro_file_reader](README.md)
