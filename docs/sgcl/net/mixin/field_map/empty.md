[sgcl](../../../README.md) › [net](../../README.md) › [mixin](../README.md) › [field_map](README.md)

# sgcl::net::mixin::field_map\<D\>::empty

```cpp
bool empty() const noexcept(noexcept(std::declval<const D&>().size()));
```

Checks whether there is no field: `size() == 0` of `D`. Every member's `size()` is `noexcept`, and so is its
`empty()`.

## Parameters

None.

## Return value

`true` when there is no field.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/grpc.h>
#include <sgcl/net/http.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::http::headers h;
    println("{}", h.empty());
    h.set("Accept", "*/*").erase("Accept");
    println("{}", h.empty());

    net::grpc::metadata m;
    m.add("a", "1");
    println("{}", m.empty());

    println("{} {} {}", net::query_params().empty(), net::query_params("?").empty(),
            net::query_params("a").empty());
}
```

Output:

```text
true
true
false
true true false
```

## See also

- [http::headers::size](../../http/headers/size.md), [grpc::metadata::size](../../grpc/metadata/size.md),
  [query_params::size](../../query_params/size.md): the number of fields
- [sgcl::net::mixin::field_map](README.md)
