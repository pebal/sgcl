[sgcl](../../../README.md) › [async](../../README.md) › [mixin](../README.md) › [pacer](README.md)

# sgcl::async::mixin::pacer\<D\>::pending

```cpp
bool pending() const noexcept;
```

Checks whether a call waits for its time: a call was made that the function has not covered yet, and was not
cancelled. Of a [debounce](../../debounce/README.md), the call pending since the function last ran, which runs `wait`
after the last call of the burst; of a [throttle](../../throttle/README.md), the trailing call of the period, made
after the function last started, which runs at the period's end. Once the token given to the constructor is stopped,
nothing waits.

## Parameters

None.

## Return value

`true` while a call waits; `false` when none does, and always once the token is stopped.

## Complexity

Constant: a look at the token and two atomic loads.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    async::debounce d(1s, [] {});
    println("{}", d.pending());
    d();
    println("{}", d.pending());

    async::throttle t(1s, [] {});
    t();  // the leading call: at once
    println("{}", t.pending());
    t();  // inside the period: the trailing call
    println("{}", t.pending());
}
```

Output:

```text
false
true
false
true
```

## See also

- [cancel](cancel.md): the call that waits dropped
- [sgcl::async::mixin::pacer\<D\>](README.md)
