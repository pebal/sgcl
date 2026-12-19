[sgcl](../../README.md) › [encoding](../README.md) › [avro](README.md)

# sgcl::encoding::avro::single_object

```cpp
static vector<byte> single_object(span<const byte> datum, const avro_schema& s);
```

A datum framed in the specification's single object encoding: the marker `C3 01`, the schema's
[fingerprint](../avro_schema/fingerprint.md) in 8 bytes little-endian, the datum. A reader tells the schema by the
fingerprint, as a message on a queue needs.

## Parameters

| Parameter | Description |
|---|---|
| `datum` | the datum, written with `s` |
| `s` | its schema |

## Return value

The framed bytes, 10 more than the datum.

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

    auto datum = encoding::avro::encode(user{"Al", 3, nullopt}, schema);
    auto message = encoding::avro::single_object(datum, schema);
    message.resize(10);
    println(encoding::hex::encode(message));
}
```

Output:

```text
c301e46a436adc9b3c90
```

## See also

- [split_single_object](split_single_object.md)
- [sgcl::encoding::avro](README.md)
