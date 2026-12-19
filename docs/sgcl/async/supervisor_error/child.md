[sgcl](../../README.md) › [async](../README.md) › [supervisor_error](README.md)

# sgcl::async::supervisor_error::child

```cpp
const string& child() const noexcept;
```

The name of the child that ended too often, as it was [added](../supervisor/add.md).

## Parameters

None.

## Return value

The child's name.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    async::supervisor s({.max_restarts = 0, .on_exit = [](const async::child_exit&) {}});
    s.add("cache", []() -> async::task<> { throw runtime_error("full"); co_return; });
    println("{}", s.run().wait().error().child());
}
```

Output:

```text
cache
```

## See also

- [error](error.md): its last failure
- [sgcl::async::supervisor_error](README.md)
