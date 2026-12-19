[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [metadata](README.md)

# sgcl::net::grpc::metadata::get

```cpp
optional<string> get(string_view key) const;
```

Returns the first value of the key, compared without case; for a `-bin` key its base64, as it goes on the wire.

## Parameters

| Parameter | Description |
|---|---|
| `key` | the key |

## Return value

The value, or `nullopt` when the key has none.

## Complexity

Linear in the fields.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/grpc.h>

using namespace sgcl;

int main() {
    net::grpc::metadata m;
    m.add("user-agent", "probe/2");
    println("{} {}", *m.get("User-Agent"), m.get("missing").has_value());
}
```

Output:

```text
probe/2 false
```

## See also

- [get_all](get_all.md): every value of the key
- [binary](binary.md): a -bin key's bytes
- [sgcl::net::grpc::metadata](README.md)
