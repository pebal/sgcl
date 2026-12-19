[sgcl](../../README.md) › [async](../README.md) › [supervisor_error](README.md)

# sgcl::async::supervisor_error::error

```cpp
const string& error() const noexcept;
```

The text of the last failure of the child: its exception's `what()`, or its error's `message()`; empty when its last
end was no failure (a permanent child that kept ending well).

## Parameters

None.

## Return value

The text of the last failure.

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
    println("{}", s.run().wait().error().error());
}
```

Output:

```text
full
```

## See also

- [child](child.md): which child
- [sgcl::async::supervisor_error](README.md)
