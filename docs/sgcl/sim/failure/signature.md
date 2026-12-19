[sgcl](../../README.md) › [sim](../README.md) › [failure](README.md)

# sgcl::sim::failure::signature

```cpp
const string& signature() const;
```

Returns what failed: the text of the check, the error the test returned, an exception's type and
`what()` (`std::runtime_error: boom`), or what a limit or an escape names. Two failures are the same failure when
their kinds and signatures are equal, which is what the shrinking keeps.

## Parameters

None.

## Return value

The signature.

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
    auto r = sim::run(1, [](sim::world) -> async::task<> {
        throw std::out_of_range("index 9");
        co_return;
    }, {.trace = sim::trace_level::off});
    println("{}", r.error().signature());
}
```

Output:

```text
std::out_of_range: index 9
```

## See also

- [sgcl::sim::failure](README.md)
