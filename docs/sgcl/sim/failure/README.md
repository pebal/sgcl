[sgcl](../../README.md) › [sim](../README.md)

# sgcl::sim::failure

```cpp
#include <sgcl/sim/failure.h>   // or <sgcl/sim.h>

namespace sgcl::sim {
    class failure {
    public:
        using families = sgcl::families<sgcl::family::error>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::sim::failure` is why a run failed: its [kind](kind.md), the [seed](seed.md), what failed (its
[signature](signature.md): the check's text, the exception's type and `what()`), the [step](step.md) and the virtual
[time](at.md) it failed at, the [faults](faults.md) that fired (after [explore](../explore.md)'s shrinking, the ones it
needs) and the [trace](trace_path.md) written for it. Its [message](message.md) is one line with all of it and the
command that replays it. A value: a handle of one word to a state nobody changes. Like every error type of the
library it is visible from the shared library, so that its type is one in the library and in the program, though
the simulation variant of the library is built as a static library alone.

## Rules

- A handle of one word: a copy is the same failure, and so is the failure moved from (a move copies the word).
- A failure made by its [default constructor](failure.md) is empty: it has no `operator bool` nor `==`, and every operation,
  [message](message.md) and the observers, throws `std::logic_error` at the call
  (`sgcl::sim::failure: an operation on an empty handle (default-constructed)`). A run and an exploration give a
  failure that is never empty.
- Declares [family::error](../../core/family/error.md), the family of the library's errors: a function over any of them,
  `const req::declares<family::error> auto&`, takes it, and the text they share is the error's own
  [message](message.md).

## Member functions

| Function | Description |
|---|---|
| [(constructor)](failure.md) | an empty failure, or a copy of one |
| [message](message.md) | one line: the kind, the seed, the signature, the faults, the trace, the replay |

#### Observers

| Function | Description |
|---|---|
| [kind](kind.md) | why the run failed |
| [seed](seed.md) | the seed that replays it |
| [scenario](scenario.md) | the scenario's name, empty for a function's run |
| [signature](signature.md) | what failed |
| [step](step.md) | the step it failed at |
| [at](at.md) | the virtual time it failed at |
| [faults](faults.md) | the fault ids that fired |
| [trace_path](trace_path.md) | the trace written, empty when none was |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/sim.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    auto r = sim::run(8, [](sim::world w) -> async::task<> {
        co_await async::sleep(2s);
        w.check(false, "the invariant");
    }, {.trace = sim::trace_level::off});
    sim::failure f = r.error();
    println("{} at seed {}, {} in", f.signature(), f.seed(), f.at().to_string());
}
```

Output:

```text
the invariant at seed 8, 2s in
```

## See also

- [run](../run.md), [explore](../explore.md)
- [sgcl::sim](../README.md)
- [family::error](../../core/family/error.md): the family of the library's errors, taken by `const req::declares<family::error> auto&`
