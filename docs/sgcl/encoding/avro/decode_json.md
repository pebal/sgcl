[sgcl](../../README.md) › [encoding](../README.md) › [avro](README.md)

# sgcl::encoding::avro::decode_json

```cpp
static expected<json, error> decode_json(span<const byte> data, const avro_schema& writer,          // (1)
                                         const avro_options& o = {});
static expected<json, error> decode_json(span<const byte> data, const avro_schema& writer,          // (2)
                                         const avro_schema& reader, const avro_options& o = {});
```

1. The binary encoding of `writer` as a [json](../json/README.md) of Avro's JSON encoding.
2. The same read as `reader`: the json of the reader's JSON encoding (schema resolution).

## How it works

The datum is walked by an explicit stack, not by recursion, so a datum of a recursive schema nests to `max_depth` on
any thread's stack; the json is built as the walk closes each record, array and map. What it walks is bounded by its
bytes whatever the schema's shape: at most 1024 values, its schema's free walk (the values any datum of the root
walks, at most 1024 and 16 a byte of the schema's text) and 16 a byte of the datum; the root's whole walk is charged
first, then each block of an array or a map its count times its item's walk and each union value its branch's walk,
and past it the decoding stops with `limit_exceeded`.

(2) first resolves the datum into the reader's binary encoding by a plan of the pairs of the two schemas' types it
reaches, as [decode](decode.md) does (each pair made and checked once, at most 16 steps a byte of the two texts and
4096; a writer's field read into the first reader field of its name or alias; the reader's defaults copied as
encoded at parse), then builds the json of that, bounded alike by those bytes and the reader's schema.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the datum |
| `writer` | the schema it was written with |
| `reader` | the schema it is read as |
| `o` | the bounds ([avro_options](../avro_options.md)) |

## Return value

The json, or the [error](../error/README.md) of the datum with its byte, as [decode](decode.md)'s.

## Complexity

Linear in the datum and the schemas' texts.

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

    auto bytes = encoding::avro::encode(user{"Ann", 7, "a@example.com"}, schema);
    println(encoding::avro::decode_json(bytes, schema)->to_string());
}
```

Output:

```text
{"name":"Ann","id":7,"email":{"string":"a@example.com"}}
```

## See also

- [encode_json](encode_json.md)
- [to_json_text](to_json_text.md)
- [sgcl::encoding::avro](README.md)
