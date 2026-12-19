[sgcl](../../README.md) › [office](../README.md) › [avro_file_writer](README.md)

# sgcl::office::avro_file_writer::create

```cpp
static expected<avro_file_writer, error> create(const string& path, const encoding::avro_schema& s,    // (1)
                                                const avro_write_options& o = {});
static expected<avro_file_writer, error> create(const io::writer& out,                                 // (2)
                                                const encoding::avro_schema& s,
                                                const avro_write_options& o = {});
```

A writer of records of the schema `s`, its header written now:

1. Into a new file, made or emptied; the file is closed by [close](close.md).
2. Into a stream, the caller's, written to and never closed.

## Parameters

| Parameter | Description |
|---|---|
| `path` | the file |
| `out` | the stream |
| `s` | the records' schema |
| `o` | the codec, the block, the metadata ([avro_write_options](../avro_write_options.md)) |

## Return value

The writer, or the [error](../error/README.md): `invalid_argument` for an empty schema, a level the codec has not,
metadata named `avro.*`; `io` for a file that cannot be made or a failed write.

## Complexity

Linear in the schema and the metadata.

## Exceptions

- (1) None.
- (2) `std::invalid_argument` when `out` is an empty writer (default-constructed, or made of an empty stream or a
  null pointer), at the call; nothing is made.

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

    io::buffer out;
    println(office::avro_file_writer::create(out, schema).has_value());
    println(office::avro_file_writer::create(out, encoding::avro_schema()).error().message());
}
```

Output:

```text
true
an empty schema
```

## See also

- [avro_write_options](../avro_write_options.md)
- [sgcl::office::avro_file_writer](README.md)
