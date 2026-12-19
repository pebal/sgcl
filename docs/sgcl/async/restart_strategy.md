[sgcl](../README.md) › [async](README.md)

# sgcl::async::restart_strategy

```cpp
#include <sgcl/async/supervisor.h>   // or <sgcl/async.h>

namespace sgcl::async {
    enum class restart_strategy : uint8_t {
        one_for_one,
        one_for_all,
        rest_for_one
    };
}
```

`sgcl::async::restart_strategy` is which children a [supervisor](supervisor/README.md) starts again when one of them
ends and is to be started again, OTP's strategies.

| Value | Description |
|---|---|
| `one_for_one` | the child alone |
| `one_for_all` | every child: the others are stopped through their tokens, their ends received, and all are started again in order (a temporary one that was stopped stays down) |
| `rest_for_one` | the child and the ones added after it, stopped and started again the same way: children that depend on the ones before them |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    async::supervisor_options o;
    o.strategy = async::restart_strategy::rest_for_one;
    println("{}", o.strategy == async::restart_strategy::rest_for_one);
}
```

Output:

```text
true
```

## See also

- [supervisor_options](supervisor_options.md): where the strategy is set
- [child_restart](child_restart.md): which ends are restarted
