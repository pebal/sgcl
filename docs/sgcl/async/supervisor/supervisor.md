[sgcl](../../README.md) › [async](../README.md) › [supervisor](README.md)

# sgcl::async::supervisor::supervisor

```cpp
explicit supervisor(supervisor_options options = {});    // (1)
supervisor(const supervisor& other) noexcept;            // (2)
supervisor(supervisor&& other) noexcept;                 // (3)
```

1. A supervisor with no children yet and the [options](../supervisor_options.md): its strategy, its limit of restarts
   within a period, the spacing of the restarts, its name and its report.
- (2–3) The same supervisor as `other`: a copy of its word. A move copies the word too.

## Parameters

| Parameter | Description |
|---|---|
| `options` | the strategy, the limits, the spacing, the name and the report |
| `other` | the supervisor shared |

## Complexity

- (1) Constant: the state.
- (2–3) Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    async::supervisor a;
    async::supervisor b({.strategy = async::restart_strategy::one_for_all, .max_restarts = 10, .within = 1min});
    async::supervisor c = b;
    println("{} {} {}", a.children(), b == c, a == b);
}
```

Output:

```text
0 true false
```

## See also

- [supervisor_options](../supervisor_options.md): what the options say
- [sgcl::async::supervisor](README.md)
