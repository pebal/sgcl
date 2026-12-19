[sgcl](../../README.md) › [encoding](../README.md) › [avro_schema](README.md)

# sgcl::encoding::avro_schema::canonical

```cpp
string canonical() const;
```

The schema's [Parsing Canonical Form](https://avro.apache.org/docs/1.12.0/specification/#parsing-canonical-form-for-schemas):
full names, only the attributes that matter to parsing (`type`, `name`, `fields`, `symbols`, `items`, `values`,
`size`) in that order, no white space, a primitive as its name. Two schemas a reader parses alike have the same form.

## Parameters

None.

## Return value

The canonical form; empty for an empty schema.

## Complexity

Constant: the form is written once, when the schema is made, and kept.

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

    println(schema.canonical());
}
```

Output:

```text
{"name":"user","type":"record","fields":[{"name":"name","type":"string"},{"name":"id","type":"long"},{"name":"email","type":["null","string"]}]}
```

## See also

- [fingerprint](fingerprint.md)
- [sgcl::encoding::avro_schema](README.md)
