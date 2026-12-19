[sgcl](../../README.md) › [office](../README.md) › [avro_file_reader](README.md)

# sgcl::office::avro_file_reader::schema

```cpp
const encoding::avro_schema& schema() const;
```

The writer's [schema](../../encoding/avro_schema/README.md), the header's `avro.schema`: what every record was written
with.

## Parameters

None.

## Return value

The schema.

## Complexity

Constant.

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

    println(office::avro_file_reader::open(file)->schema().canonical());
}
```

Output:

```text
{"name":"user","type":"record","fields":[{"name":"name","type":"string"},{"name":"id","type":"long"},{"name":"email","type":["null","string"]}]}
```

## See also

- [sgcl::office::avro_file_reader](README.md)
