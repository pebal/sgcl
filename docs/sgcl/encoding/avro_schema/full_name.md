[sgcl](../../README.md) › [encoding](../README.md) › [avro_schema](README.md)

# sgcl::encoding::avro_schema::full_name

```cpp
string full_name() const;
```

The full name of the root when it is a named type (a record, an enum, a fixed): its namespace, a dot and its name,
`"org.example.User"`. Empty for a root of another type.

## Parameters

None.

## Return value

The full name, or an empty string.

## Complexity

Linear in the name.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::avro_schema md5(R"({"type": "fixed", "name": "md5", "namespace": "org.x",
                                   "size": 16})");
    println(md5.full_name());
    println("[{}]", encoding::avro_schema("\"string\"").full_name());
}
```

Output:

```text
org.x.md5
[]
```

## See also

- [sgcl::encoding::avro_schema](README.md)
