[sgcl](../../README.md) › [async](../README.md)

# sgcl::async::circuit_open

```cpp
#include <sgcl/async/circuit_breaker.h>   // or <sgcl/async.h>

namespace sgcl::async {
    class circuit_open {
    public:
        using families = sgcl::families<sgcl::family::error>;
    };
}
```

The error of a call a [circuit_breaker](../circuit_breaker/README.md) refused: what its [call](../circuit_breaker/call.md) gives
in `expected<R, circuit_open>` when the circuit is open, or half-open with its trial calls taken. A value, not an
exception, as every failure of the library; it carries nothing but its kind: `message()` says what it is, and every
`circuit_open` equals every other. gobreaker's counterpart is `ErrOpenState`.

## Rules

- Declares [family::error](../../core/family/error.md), the family of the library's errors: a function over any of them,
  `const req::declares<family::error> auto&`, takes it, and the text they share is the error's own
  [message](message.md).

## Member functions

| Function | Description |
|---|---|
| `(constructor)` | the implicit ones: a `circuit_open`, copied freely |
| [message](message.md) | the text of the error, `"the circuit is open"` |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | compares two errors: always equal |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    async::circuit_breaker b;
    b.trip();
    auto r = b.call([] { return 7; });
    if (!r) {
        println("{}", r.error().message());
    }
}
```

Output:

```text
the circuit is open
```

## See also

- [circuit_breaker](../circuit_breaker/README.md): the breaker that refuses
- [timed_out](../timed_out/README.md): the error of a race lost to the time
- [family::error](../../core/family/error.md): the family of the library's errors, taken by `const req::declares<family::error> auto&`
