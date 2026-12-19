[sgcl](../../README.md) › [async](../README.md) › [supervisor](README.md)

# sgcl::async::supervisor::children

```cpp
size_t children() const noexcept;
```

The children [added](add.md) to the supervisor.

## Parameters

None.

## Return value

The number of children.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    async::supervisor s;
    println("{}", s.children());
    s.add("a", []() -> async::task<> { co_return; });
    println("{}", s.children());
}
```

Output:

```text
0
1
```

## See also

- [add](add.md): a child added
- [sgcl::async::supervisor](README.md)
