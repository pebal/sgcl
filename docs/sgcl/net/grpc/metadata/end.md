[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [metadata](README.md)

# sgcl::net::grpc::metadata::end

```cpp
http::headers::iterator end() const noexcept;
```

Returns the iterator past the last field.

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
    m.add("a", "1");
    println("{}", m.begin() == m.end());
}
```

Output:

```text
false
```

## See also

- [begin](begin.md)
- [sgcl::net::grpc::metadata](README.md)
