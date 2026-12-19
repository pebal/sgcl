[sgcl](../README.md) › [async](README.md)

# sgcl::async::child_exit

```cpp
#include <sgcl/async/supervisor.h>   // or <sgcl/async.h>

namespace sgcl::async {
    struct child_exit {
        string child;
        bool failed = false;
        string error;
        bool restarting = false;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::async::child_exit` is an end of a child of a [supervisor](supervisor/README.md), as the `on_exit` of its
[options](supervisor_options.md) is told of it: which child, whether it failed and why, and whether the supervisor
starts it again.

## Member objects

| Member | Description |
|---|---|
| `child` | the name the child was [added](supervisor/add.md) with |
| `failed` | whether it failed: an exception, or an `expected` holding an error |
| `error` | the failure's text: the exception's `what()`, the error's `message()`; empty for an end that was no failure |
| `restarting` | whether the supervisor starts the child again: false when it ended for good, when the run gives up, and when the run is stopped |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    async::supervisor s({.on_exit = [](const async::child_exit& e) {
        println("{} failed={} restarting={}", e.child, e.failed, e.restarting);
    }});
    s.add("once", []() -> async::task<> { co_return; }, async::child_restart::temporary);
    s.run().wait();
}
```

Output:

```text
once failed=false restarting=false
```

## See also

- [supervisor_options](supervisor_options.md): `on_exit`
- [supervisor](supervisor/README.md): who reports it
