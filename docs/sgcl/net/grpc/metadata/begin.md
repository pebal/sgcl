[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [metadata](README.md)

# sgcl::net::grpc::metadata::begin

```cpp
http::headers::iterator begin() const noexcept;
```

Returns an iterator to the first field: a `pair<string, string>` of the key and the value (a `-bin` value in its base64), in the order the fields were added or came.

## Parameters

None.

## Return value

The iterator.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/grpc.h>

using namespace sgcl;

int main() {
    net::grpc::metadata m;
    m.add("tenant", "acme").add("region", "eu");
    for (auto f : m) {
        println("{}={}", f.first, f.second);
    }
}
```

Output:

```text
tenant=acme
region=eu
```

## See also

- [end](end.md)
- [sgcl::net::grpc::metadata](README.md)
