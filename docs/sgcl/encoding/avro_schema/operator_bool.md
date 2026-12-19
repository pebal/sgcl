[sgcl](../../README.md) › [encoding](../README.md) › [avro_schema](README.md)

# sgcl::encoding::avro_schema::operator bool

```cpp
explicit operator bool() const noexcept;
```

Whether the schema is one: `false` for a default-constructed schema.

## Parameters

None.

## Return value

`true` for a schema.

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

    println("{} {}", bool(schema), bool(encoding::avro_schema()));
}
```

Output:

```text
true false
```

## See also

- [sgcl::encoding::avro_schema](README.md)
