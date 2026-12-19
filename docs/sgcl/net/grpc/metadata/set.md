[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [metadata](README.md)

# sgcl::net::grpc::metadata::set

```cpp
metadata& set(const string& key, const string& value);
```

Sets the key's value: the first field of the key takes it, the others of the key go; a field at the end when there was none.

## Parameters

| Parameter | Description |
|---|---|
| `key` | the key, not ending in `-bin` |
| `value` | printable ASCII |

## Return value

`*this`.

## Complexity

Linear in the fields.

## Exceptions

- `invalid_argument` for a key empty or outside 0-9 a-z `_` `-` `.` (a capital is taken as its lower case), for a key that ends in `-bin` ([set_binary](set_binary.md)), and for a value outside printable ASCII.

The metadata is left as it was.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/grpc.h>

using namespace sgcl;

int main() {
    net::grpc::metadata m;
    m.add("x-trace", "a").add("x-trace", "b");
    m.set("x-trace", "c");
    println("{} {}", m.size(), *m.get("x-trace"));
}
```

Output:

```text
1 c
```

## See also

- [add](add.md): a value appended
- [sgcl::net::grpc::metadata](README.md)
