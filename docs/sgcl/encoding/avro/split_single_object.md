[sgcl](../../README.md) › [encoding](../README.md) › [avro](README.md)

# sgcl::encoding::avro::split_single_object

```cpp
static expected<pair<uint64_t, slice<const byte>>, error> split_single_object(const slice<const byte>& message) noexcept;
```

A single object's schema fingerprint and its datum: a view of `message`, never copied.

## Parameters

| Parameter | Description |
|---|---|
| `message` | the single object |

## Return value

The fingerprint and the datum, or the [error](../error/README.md): `unexpected_end` for fewer than 10 bytes, `syntax`
for a message that does not begin `C3 01`.

## Complexity

Constant.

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

    auto bytes = encoding::avro::encode(user{"Al", 3, nullopt}, schema);
    auto message = encoding::avro::single_object(bytes, schema);
    auto [fingerprint, datum] = encoding::avro::split_single_object(message).value();
    println(fingerprint == schema.fingerprint());
    println(encoding::avro::decode<user>(datum, schema)->name);
}
```

Output:

```text
true
Al
```

## See also

- [single_object](single_object.md)
- [sgcl::encoding::avro](README.md)
