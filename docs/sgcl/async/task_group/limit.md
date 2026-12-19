[sgcl](../../README.md) › [async](../README.md) › [task_group](README.md)

# sgcl::async::task_group::limit

```cpp
size_t limit() const noexcept;
```

The most children the group runs at once, as its [constructor](task_group.md) was given it: 0 for no limit.

## Parameters

None.

## Return value

The limit, or 0.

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
    async::task_group free;
    async::task_group eight(8);
    println("{} {}", free.limit(), eight.limit());
}
```

Output:

```text
0 8
```

## See also

- [try_go](try_go.md): a child only with a free slot
- [sgcl::async::task_group](README.md)
