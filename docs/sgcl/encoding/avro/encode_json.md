[sgcl](../../README.md) › [encoding](../README.md) › [avro](README.md)

# sgcl::encoding::avro::encode_json

```cpp
static expected<vector<byte>, error> encode_json(const json& value, const avro_schema& s);
```

A [json](../json/README.md) of Avro's JSON encoding of `s` in the binary encoding: a record as an object of its
fields (a missing one by its default), a union's value as `{"type": value}` with the branch's name (or `null`),
bytes and fixed as strings of the code points 0 to 255, an enum as its symbol. A record's fields are taken first
to last, so of several faults the one reported is the first in the fields' order.

## How it works

The json is walked by an explicit stack of a frame a level (48 bytes: a view of the value inside the json given,
its place — a field's name, a map's key or an element's index — and its next child), its children taken one at a
time, so a deep json costs no stack of the thread's and no copy of a key or a path; the path is made from the frames
only for the error. Past 16 members a record's fields are found by the object's index, past 16 branches a union's
value by its branch's name through the union's index, past 16 symbols an enum's by a binary search; smaller ones are
scanned. A missing field takes its default's bytes, encoded once when the schema was parsed.

## Parameters

| Parameter | Description |
|---|---|
| `value` | the json |
| `s` | the schema |

## Return value

The bytes, or the [error](../error/README.md) `type_mismatch` with the path where the json does not match: a value
of another kind, a field with no member and no default, a default that does not encode (`"a default that holds
itself"`).

## Complexity

Linear in the value.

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

    auto cy = encoding::json::parse(R"({"name": "Cy", "id": 2,
                                        "email": {"string": "cy@example.com"}})");
    auto bytes = encoding::avro::encode_json(*cy, schema);
    println(encoding::avro::decode<user>(*bytes, schema)->email.value());
    auto bad = encoding::json::parse(R"({"name": 5})").value();
    println(encoding::avro::encode_json(bad, schema).error().message());
}
```

Output:

```text
cy@example.com
offset 0 /name: a string expected, a number found
```

## See also

- [decode_json](decode_json.md)
- [sgcl::encoding::avro](README.md)
