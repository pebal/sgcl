[sgcl](../README.md) › [async](README.md)

# sgcl::async::child_restart

```cpp
#include <sgcl/async/supervisor.h>   // or <sgcl/async.h>

namespace sgcl::async {
    enum class child_restart : uint8_t {
        permanent,
        transient,
        temporary
    };
}
```

`sgcl::async::child_restart` is when a child of a [supervisor](supervisor/README.md) is started again, OTP's restart
types, given to [add](supervisor/add.md).

| Value | Description |
|---|---|
| `permanent` | whenever it ends, a failure or not: a consumer that is meant to run for as long as the program |
| `transient` | only after a failure: a job that is done when it succeeds |
| `temporary` | never: a child started once |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    atomic<int> runs = 0;
    async::supervisor s({.on_exit = [](const async::child_exit&) {}});
    s.add("job", [&runs]() -> async::task<> {
        if (++runs < 3) {
            throw runtime_error("retry me");
        }
        co_return;
    }, async::child_restart::transient);
    s.run().wait();  // ends when the job succeeds
    println("{} runs", runs.load());
}
```

Output:

```text
3 runs
```

## See also

- [add](supervisor/add.md): where it is given
- [restart_strategy](restart_strategy.md): which children a restart takes along
