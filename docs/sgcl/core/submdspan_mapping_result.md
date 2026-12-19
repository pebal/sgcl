[sgcl](../README.md) › [core](README.md)

# sgcl::submdspan_mapping_result\<LayoutMapping\>

```cpp
#include <sgcl/core/mdspan.h>   // not in <sgcl/core.h>

namespace sgcl {
    template<class LayoutMapping>
    struct submdspan_mapping_result {
        LayoutMapping mapping = LayoutMapping();
        size_t offset;
    };
}
```

C++26's `std::submdspan_mapping_result`: what a layout's `submdspan_mapping` gives for a part — the part's mapping
and the offset of its first element in the source. The customization point of a layout of one's own:
[submdspan](submdspan.md) calls `submdspan_mapping(src.mapping(), slices...)`, found beside the mapping's type, for a
layout other than the three of the standard.

## Member objects

| Member | Description |
|---|---|
| `mapping` | the part's mapping |
| `offset` | the offset of the part's first element in the source |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/mdspan.h>
#include <sgcl/io.h>
#include <array>

using namespace sgcl;

int main() {
    submdspan_mapping_result<layout_right::mapping<dims<1>>> r{layout_right::mapping<dims<1>>(dims<1>(4)), 8};
    println("{} {}", r.mapping.required_span_size(), r.offset);
}
```

Output:

```text
4 8
```

## See also

- [submdspan](submdspan.md), [sgcl::core](README.md)
