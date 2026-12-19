[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [metadata](README.md)

# sgcl::net::grpc::metadata::get_all

```cpp
vector<string> get_all(string_view key) const;
```

Returns every value of the key, in the order they were added or came.

## Parameters

| Parameter | Description |
|---|---|
| `key` | the key |

## Return value

The values; empty when the key has none.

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
    m.add("route", "eu").add("zone", "a").add("route", "us");
    println("{}", m.get_all("route").size());
}
```

Output:

```text
2
```

## See also

- [get](get.md): the first value
- [sgcl::net::grpc::metadata](README.md)
