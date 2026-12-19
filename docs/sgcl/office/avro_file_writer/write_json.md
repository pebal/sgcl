[sgcl](../../README.md) › [office](../README.md) › [avro_file_writer](README.md)

# sgcl::office::avro_file_writer::write_json

```cpp
expected<void, error> write_json(const encoding::json& value) const;
```

A [json](../../encoding/json/README.md) of Avro's JSON encoding as the next record, as
[avro::encode_json](../../encoding/avro/encode_json.md) encodes it.

## Parameters

| Parameter | Description |
|---|---|
| `value` | the record as json |

## Return value

Nothing, or the [error](../error/README.md): `type_mismatch` with the path where the json does not match the schema
(the first fault in the fields' order),
`invalid_argument` after [close](close.md), `io` for a failed write.

## Complexity

Linear in the value; a block's compression when it fills.

## Exceptions

`std::logic_error` when the writer is an empty handle (default-constructed).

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
    auto w = office::avro_file_writer::create(out, schema).value();
    auto ann = encoding::json::parse(R"({"name": "Ann", "id": 1, "email": null})").value();
    println(w.write_json(ann).has_value());
    auto bob = encoding::json::parse(R"({"name": "Bob"})").value();
    println(w.write_json(bob).error().message());
}
```

Output:

```text
true
offset 0 /id: a field without a value or a default
```

## See also

- [write](write.md)
- [sgcl::office::avro_file_writer](README.md)
