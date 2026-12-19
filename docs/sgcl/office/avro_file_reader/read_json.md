[sgcl](../../README.md) › [office](../README.md) › [avro_file_reader](README.md)

# sgcl::office::avro_file_reader::read_json

```cpp
generator<expected<encoding::json, error>> read_json() const;
```

The records, in order, as [json](../../encoding/json/README.md) values of Avro's JSON encoding, for a file whose
schema the program has no type for.

## How it works

Each record is decoded from the block the reader holds as [avro::decode_json](../../encoding/avro/decode_json.md)
decodes a datum, by an explicit stack, under one bound for the file, as [read](read.md)'s: at most 1024 values, the
schema's free walk once and 16 a byte of the blocks read so far.

The generator holds the block it is reading, as [read](read.md)'s does: a second generator of the same reader, a
`read` or another `read_json`, takes the blocks the first has not and changes none of its records, and each
generator in the middle of a block keeps that block in memory ([How it works](README.md#how-it-works)). A block of
no records gives none, and the generator takes the next: the records end where the file's bytes end after a sync
marker, never at an empty block, and a run of empty blocks costs their bytes and their sync markers, nothing kept.

## Parameters

None.

## Return value

A generator of json, every record of every block to the end of the file, none from a block of no records; its last
element the [error](../error/README.md), as of [read](read.md).

## Complexity

Linear in the file and the schema's text.

## Exceptions

`std::logic_error` when the reader is an empty handle (default-constructed), at the call: no generator is made.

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

    for (auto& j : office::avro_file_reader::open(file)->read_json()) {
        println(j->to_string());
    }
}
```

Output:

```text
{"name":"Ann","id":1,"email":{"string":"ann@example.com"}}
{"name":"Bob","id":2,"email":null}
```

## See also

- [read](read.md)
- [sgcl::office::avro_file_reader](README.md)
