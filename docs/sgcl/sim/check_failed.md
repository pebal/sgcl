[sgcl](../README.md) › [sim](README.md)

# sgcl::sim::check_failed

```cpp
#include <sgcl/sim/failure.h>   // or <sgcl/sim.h>

namespace sgcl::sim {
    class check_failed : public std::exception {
    public:
        explicit check_failed(const char* what);
        const char* what() const noexcept override;
    };
}
```

`sgcl::sim::check_failed` is what [world::check](world/check.md) throws when its check is false, so that the task that
made it ends there instead of running on into confusing errors. The run has recorded the failure before the throw:
a program that catches every exception changes nothing. `what()` is the check's text.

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
        try {
            w.check(false, "caught");
        } catch (const sim::check_failed& e) {
            println("{}", e.what());
        }
        co_return;
    }, {.trace = sim::trace_level::off});
    println("failed anyway: {}", !r);
}
```

Output:

```text
caught
failed anyway: true
```

## See also

- [world::check](world/check.md)
- [sgcl::sim](README.md)
