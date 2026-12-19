[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [metadata](README.md)

# sgcl::net::grpc::metadata::binary

```cpp
optional<vector<byte>> binary(string_view key) const;
```

Returns the bytes of the first value of a `-bin` key: its base64 decoded, with its padding or without, as a sender may write it.

## Parameters

| Parameter | Description |
|---|---|
| `key` | the key |

## Return value

The bytes; `nullopt` when the key has none, or its value is not base64.

## Complexity

Linear in the value.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/grpc.h>

using namespace sgcl;

int main() {
    net::grpc::metadata m;
    byte raw[] = {byte('h'), byte('i')};
    m.add_binary("greeting-bin", raw);
    auto b = m.binary("greeting-bin");
    println("{}", string(*b));
}
```

Output:

```text
hi
```

## See also

- [add_binary](add_binary.md)
- [sgcl::net::grpc::metadata](README.md)
