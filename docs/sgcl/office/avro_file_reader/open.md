[sgcl](../../README.md) › [office](../README.md) › [avro_file_reader](README.md)

# sgcl::office::avro_file_reader::open

```cpp
static expected<avro_file_reader, error> open(const string& path,                       // (1)
                                              const encoding::avro_options& o = {});
static expected<avro_file_reader, error> open(const io::reader& in,                     // (2)
                                              const encoding::avro_options& o = {});
```

A reader of a container file, its header read now:

1. Of a file, opened and read through.
2. Of a stream (a file, an [io::buffer](../../io/buffer/README.md), a socket), read as the records are.

## Parameters

| Parameter | Description |
|---|---|
| `path` | the file |
| `in` | the stream |
| `o` | the bounds ([avro_options](../../encoding/avro_options.md)) |

## Return value

The reader, or the [error](../error/README.md): `io` for a file that does not open or a failed read;
`not_recognized` for data that does not begin with the magic `Obj` 1; `corrupt` for a header without its schema or
with one that is no schema; `unsupported` for a codec the reader does not have; `limit_exceeded` past the options.

## Complexity

Linear in the header.

## Exceptions

- (1) None.
- (2) `std::invalid_argument` when `in` is an empty reader (default-constructed, or made of an empty stream or a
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

    office::write_avro("users.avro", vector<user>{{"Ann", 1, nullopt}});
    println(office::avro_file_reader::open("users.avro")->schema().full_name());
    io::buffer text("{}");
    println(office::avro_file_reader::open(text).error().message());
}
```

Output:

```text
user
header: not an Avro container file (Obj 1)
```

## See also

- [read](read.md)
- [sgcl::office::avro_file_reader](README.md)
