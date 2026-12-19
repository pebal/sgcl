[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [metadata](README.md)

# sgcl::net::grpc::metadata::set_binary

```cpp
metadata& set_binary(const string& key, span<const byte> value);
```

Sets the bytes of a key that ends in `-bin`, as [set](set.md) sets a value: the key's other fields go. The bytes are
read during the call into their base64, as [add_binary](add_binary.md) reads them, so any contiguous memory passes: a
vector, a `std::array`, a span of any memory.

## Parameters

| Parameter | Description |
|---|---|
| `key` | the key, ending in `-bin` |
| `value` | the bytes |

## Return value

`*this`.

## Complexity

Linear in the fields and the bytes.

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
    vector<byte> one = {byte(1)};
    vector<byte> two = {byte(2), byte(2)};
    m.add_binary("token-bin", one);
    m.set_binary("token-bin", two);
    println("{} {}", m.size(), m.binary("token-bin")->size());
}
```

Output:

```text
1 2
```

## See also

- [add_binary](add_binary.md)
- [sgcl::net::grpc::metadata](README.md)
