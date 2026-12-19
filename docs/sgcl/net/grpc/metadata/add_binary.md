[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [metadata](README.md)

# sgcl::net::grpc::metadata::add_binary

```cpp
metadata& add_binary(const string& key, span<const byte> value);
```

Appends a field of bytes, under a key that ends in `-bin`: base64 without padding on the wire, as gRPC sends binary metadata; [binary](binary.md) gives the bytes back. The bytes are read during the call and copied into the field, so any contiguous memory passes, an array on the stack among it.

## Parameters

| Parameter | Description |
|---|---|
| `key` | the key, ending in `-bin` |
| `value` | the bytes |

## Return value

`*this`.

## Complexity

Linear in the bytes.

## Exceptions

- `invalid_argument` for a key empty or outside 0-9 a-z `_` `-` `.` (a capital is taken as its lower case), and for a key that does not end in `-bin`.

The metadata is left as it was.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/grpc.h>

using namespace sgcl;

int main() {
    net::grpc::metadata m;
    byte raw[] = {byte(0xde), byte(0xad), byte(0xbe), byte(0xef)};
    m.add_binary("trace-bin", raw);
    println("{} {}", *m.get("trace-bin"), m.binary("trace-bin")->size());
}
```

Output:

```text
3q2+7w 4
```

## See also

- [binary](binary.md): the bytes back
- [set_binary](set_binary.md)
- [sgcl::net::grpc::metadata](README.md)
