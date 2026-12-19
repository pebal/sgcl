[sgcl](../../README.md) › [encoding](../README.md) › [avro_schema](README.md)

# sgcl::encoding::avro_schema::fingerprint

```cpp
uint64_t fingerprint() const noexcept;
```

The CRC-64-AVRO (Rabin) fingerprint of the [canonical](canonical.md) form, as the specification's "Schema
Fingerprints" defines it: what a single object carries ([single_object](../avro/single_object.md)) and a schema
registry keys by. SHA-256 or MD5 of the canonical form are [crypto](../../crypto/README.md)'s.

## Parameters

None.

## Return value

The fingerprint; 0 for an empty schema.

## Complexity

Constant: computed when the schema was made.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    println("{:016x}", encoding::avro_schema("\"int\"").fingerprint());
    println("{:016x}", encoding::avro_schema("{\"type\": \"int\"}").fingerprint());
}
```

Output:

```text
7275d51a3f395c8f
7275d51a3f395c8f
```

## See also

- [canonical](canonical.md)
- [sgcl::encoding::avro_schema](README.md)
