[sgcl](../../README.md) › [encoding](../README.md) › [avro_schema](README.md)

# sgcl::encoding::avro_schema::to_string

```cpp
string to_string() const;
```

The schema's JSON as it was given to [parse](parse.md), or as [of](of.md) made it, with its documentation,
aliases, defaults and logical types: what a container file's header holds.

## Parameters

None.

## Return value

The JSON; empty for an empty schema.

## Complexity

Constant: the text is kept.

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

    println(schema.to_string());
}
```

Output:

```text
{"type":"record","name":"user","fields":[{"name":"name","type":"string"},{"name":"id","type":"long"},{"name":"email","type":["null","string"]}]}
```

## See also

- [canonical](canonical.md)
- [sgcl::encoding::avro_schema](README.md)
