[sgcl](../README.md) › [async](README.md)

# sgcl::async::circuit_state

```cpp
#include <sgcl/async/circuit_breaker.h>   // or <sgcl/async.h>

namespace sgcl::async {
    enum class circuit_state : uint8_t {
        closed,
        open,
        half_open
    };
}
```

`sgcl::async::circuit_state` is the state of a [circuit_breaker](circuit_breaker/README.md).

| Value | Description |
|---|---|
| `closed` | calls go through, their outcomes counted in the window |
| `open` | calls are refused with [circuit_open](circuit_open/README.md), until `open_for` has passed |
| `half_open` | a few trial calls go through: all succeeding close the circuit, one failing opens it |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    async::circuit_breaker b;
    b.trip();
    switch (b.state()) {
        case async::circuit_state::closed: println("closed"); break;
        case async::circuit_state::open: println("open"); break;
        case async::circuit_state::half_open: println("half-open"); break;
    }
}
```

Output:

```text
open
```

## See also

- [circuit_breaker](circuit_breaker/README.md): the breaker
- [circuit_options](circuit_options.md): `on_change`, told of each state
