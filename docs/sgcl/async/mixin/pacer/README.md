[sgcl](../../../README.md) › [async](../../README.md) › [mixin](../README.md)

# sgcl::async::mixin::pacer\<D\>

```cpp
#include <sgcl/async/mixin/pacer.h>   // or <sgcl/async.h>

namespace sgcl::async::mixin {
    template<class D>
    class pacer;
}
```

`sgcl::async::mixin::pacer<D>` is the provider of [family::pacer](../../family/pacer.md), the calls paced on the
module's clock: a [debounce](../../debounce/README.md), which puts the function off until the calls stop coming, and a
[throttle](../../throttle/README.md), which thins it to one a period. The call itself, `operator()`, is the class's:
it is what makes the two differ. What the provider gives is the look at the call that waits and its drop, the same
for both: [pending](pending.md) and [cancel](cancel.md), over the library's state of a paced call, which the class
gives the provider alone.

Both pacers of the module derive it. The class declares the family in its own `families` line; the provider declares
nothing. A pacer of the program, whose state is its own, gives its own `pending` and `cancel` and does not derive
it. It has no virtual function and no state of its own. A [rate_limiter](../../rate_limiter/README.md) is no pacer:
its callers wait their turn, and no call is put off or folded into another.

## Rules

- **What the class gives.** `D` names itself as the argument (`class debounce : public mixin::pacer<debounce>`),
  declares [family::pacer](../../family/pacer.md) in its own line, has its call, and gives the provider its state
  through a private member the provider is a friend of. The provider reaches the class through `self()`, a cast of
  itself to `D`.
- **The call that waits** is a debounce's call pending, `wait` after the last of a burst, and a throttle's trailing
  call, at the end of the period; the leading call of a throttle runs at once and never waits.
- **The handle's own.** A debounce and a throttle are handles: `pending()` and `cancel()` are `const`, and a copy
  answers for the same state.
- **An empty base.** The class keeps its size and its layout. The provider's default constructor is public, its
  copy constructor and assignment protected: it is copied only with its class, never taken by value apart from it.
- **A derived class**, `struct mine : async::debounce {}`, derives the provider through its base and inherits the
  base's line: it is a pacer, and `pending` and `cancel` answer for its state.
- **The families it looks at.** None: it calls the class's own members by name, whatever else the class declares.

## How it works

An empty base: a debounce and a throttle stay one word, a tracked word to their state. The state is the same type for
both — the count of the calls and of the ones the function covered, the end of the period, whether a timer task runs,
the token — and `pending()` and `cancel()` are one compiled function each over it, called with the class's state:
`pending()` looks at the token and compares the two counts, `cancel()` sets the count covered to the count of the
calls. Neither allocates, locks or wakes a task; the timer task, when one runs, finds nothing to run at its time.

## Template parameters

| Parameter | Description |
|---|---|
| `D` | The paced call that derives the provider and names itself as the argument (`class debounce : public mixin::pacer<debounce>`). It declares [family::pacer](../../family/pacer.md) in its own line, has `operator()() const`, and gives the provider the library's state of a paced call. |

## Member functions

| Function | Description |
|---|---|
| `(constructor)` | public and default; the copy constructor and the assignment protected |

#### Observers

| Function | Description |
|---|---|
| [pending](pending.md) | checks whether a call waits for its time |

#### Modifiers

| Function | Description |
|---|---|
| [cancel](cancel.md) | drops the call that waits |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;
using namespace std::chrono_literals;

// A class of the program over a debounce: it derives the provider through its
// base, so pending and cancel answer for the save the base paces
struct autosave : async::debounce {
    autosave() : async::debounce(1s, [] { println("saved"); }) {}
};

int main() {
    autosave save;
    save();
    save();
    print("{} ", save.pending());
    save.cancel();
    println("{}", save.pending());
}
```

Output:

```text
true false
```

## See also

- [family::pacer](../../family/pacer.md): the contract, and the form a function takes
- [debounce](../../debounce/README.md), [throttle](../../throttle/README.md): the calls that derive it
- [the mixins of async](../README.md)
