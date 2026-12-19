[sgcl](../../README.md) › [sim](../README.md) › [machine](README.md)

# sgcl::sim::machine::disk

```cpp
io::simulated_disk& disk() const;
```

Returns the machine's [disk](../../io/simulated_disk/README.md), for what the test puts on it before the program runs and reads of it after.

## Parameters

None.

## Return value

The disk, the machine's for the length of the run.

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
        m.disk().add_file("/etc/app.conf", "port=8080");
        auto text = co_await m.run(io::async_read_text("/etc/app.conf"));
        println("{}", *text);
    }, {.faults = fault::none});
}
```

Output:

```text
port=8080
```

## See also

- [sgcl::sim::machine](README.md)
