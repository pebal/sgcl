[sgcl](../../README.md) › [encoding](../README.md) › [avro](README.md)

# sgcl::encoding::avro::to_json_text

```cpp
static expected<string, error> to_json_text(span<const byte> data, const avro_schema& writer);
```

The binary encoding of `writer` as the text of Avro's JSON encoding: [decode_json](decode_json.md), then its text,
compact.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the datum |
| `writer` | the schema it was written with |

## Return value

The text, or the [error](../error/README.md) of [decode_json](decode_json.md).

## Complexity

Linear in the datum.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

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

    auto bytes = encoding::avro::encode(user{"Eve", 1, nullopt}, schema);
    println(encoding::avro::to_json_text(bytes, schema).value());
}
```

Output:

```text
{"name":"Eve","id":1,"email":null}
```

## See also

- [decode_json](decode_json.md)
- [sgcl::encoding::avro](README.md)
