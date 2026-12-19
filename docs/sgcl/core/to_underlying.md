[sgcl](../README.md) › [core](README.md)

# sgcl::to_underlying

```cpp
#include <sgcl/core/utility.h>   // not in <sgcl/core.h>

namespace sgcl {
    template<class E>
    constexpr std::underlying_type_t<E> to_underlying(E e) noexcept;
}
```

The value of an enumeration in its underlying type: `static_cast<std::underlying_type_t<E>>(e)` without spelling
the type. `E` is an enumeration, scoped or not. The standard's `std::to_underlying` (C++23) when the standard
library
has it, the library's own otherwise.

## Parameters

| Parameter | Description |
|---|---|
| `e` | the enumerator |

## Return value

The value of `e`, of the enumeration's underlying type.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/utility.h>
#include <sgcl/io.h>
#include <cstdint>

using namespace sgcl;

enum class level : uint8_t { debug = 10, info = 20 };

int main() {
    println("{}", to_underlying(level::info));
    static_assert(std::is_same_v<decltype(to_underlying(level::debug)), uint8_t>);
}
```

Output:

```text
20
```

## See also

- [byteswap](byteswap.md), [unreachable](unreachable.md): the other functions of `utility.h`
- [sgcl::core](README.md)
