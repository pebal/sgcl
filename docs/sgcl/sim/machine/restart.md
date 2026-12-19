[sgcl](../../README.md) › [sim](../README.md) › [machine](README.md)

# sgcl::sim::machine::restart

```cpp
void restart() const;
```

Brings the machine up again with nothing running: its host up with no sockets, its disk as the crash left
it. The test starts the program anew with [run](run.md). A machine that is up stays as it is.

## Parameters

None.

## Return value

None.

## Complexity

Constant.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed).

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/sim.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    sim::run(1, [](sim::world w) -> async::task<> {
        auto m = w.add_machine("m");
        m.crash(io::crash_kind::power);
        m.restart();
        println("{}", m.is_up());
        co_return;
    });
}
```

Output:

```text
true
```

## See also

- [sgcl::sim::machine](README.md)
