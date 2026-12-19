[sgcl](../README.md) › [async](README.md)

# sgcl::async::supervisor_options

```cpp
#include <sgcl/async/supervisor.h>   // or <sgcl/async.h>

namespace sgcl::async {
    struct supervisor_options {
        restart_strategy strategy = restart_strategy::one_for_one;
        size_t max_restarts = 3;
        duration within = 5s;
        retry_policy backoff;
        string name;
        function<void(const child_exit&)> on_exit;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::async::supervisor_options` is how a [supervisor](supervisor/README.md) keeps its children up: which children a
restart starts again, how many restarts a period takes before the supervisor gives up (OTP's intensity and period,
with OTP's defaults), how the restarts are spaced, and who is told of the children's ends. Filled by designated
initializers: `{.strategy = restart_strategy::one_for_all, .name = "feeds"}`.

## Member objects

| Member | Description |
|---|---|
| `strategy` | which children a restart starts again: [one_for_one](restart_strategy.md), the default |
| `max_restarts` | the restarts within `within` the supervisor takes; one more ends its run. 3 by default |
| `within` | the period the restarts are counted over. 5 s by default |
| `backoff` | the waits before the restarts: the n-th restart of the period waits the policy's n-th delay (its `initial`, `multiplier`, `max_delay` and `jitter`; `attempts` and `max_elapsed` are not read). [retry_policy](retry_policy.md)'s defaults: 100 ms, doubling, up to 10 s, full jitter |
| `name` | the supervisor's name, in the line written for a failure |
| `on_exit` | told of every end of a child, a [child_exit](child_exit.md); empty, the default, writes a line on stderr for each failure |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    async::retry_policy spacing;
    spacing.initial = duration::zero();
    async::supervisor s({.max_restarts = 1, .backoff = spacing, .on_exit = [](const async::child_exit& e) {
        println("{} {} {}", e.child, e.error, e.restarting ? "restarting" : "not restarted");
    }});
    s.add("flaky", []() -> async::task<> { throw runtime_error("boom"); co_return; });
    s.run().wait();
}
```

Output:

```text
flaky boom restarting
flaky boom not restarted
```

## See also

- [supervisor](supervisor/README.md): what the options make
- [restart_strategy](restart_strategy.md): which children are started again
- [child_exit](child_exit.md): what `on_exit` is told
