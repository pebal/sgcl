[sgcl](../../README.md) › [sim](../README.md) › [failure](README.md)

# sgcl::sim::failure::trace_path

```cpp
const string& trace_path() const;
```

Returns the path of the [trace](../trace.md) written for the failure (`trace_level::failure`, the
default, runs the seed once more to write it); empty when none was written.

## Parameters

None.

## Return value

The path, or an empty string.

## Complexity

Constant.

## Exceptions

`std::logic_error` when the failure is empty (default-constructed).

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/sim.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    auto r = sim::run(1, [](sim::world w) -> async::task<> {
        w.check(false, "traced");
        co_return;
    });
    string path = r.error().trace_path();
    println("{}", path.ends_with("sgcl-sim-run-1.jsonl"));
    std::remove(path.c_str());
}
```

Output:

```text
true
```

## See also

- [sgcl::sim::failure](README.md)
