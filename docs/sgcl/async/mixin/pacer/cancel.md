[sgcl](../../../README.md) › [async](../../README.md) › [mixin](../README.md) › [pacer](README.md)

# sgcl::async::mixin::pacer\<D\>::cancel

```cpp
void cancel() const noexcept;
```

Drops the call that waits: the function does not run for the calls made so far. Of a
[debounce](../../debounce/README.md), the call pending; a call after it starts a new round. Of a
[throttle](../../throttle/README.md), the trailing call: the calls made inside the current period do not run the
function at its end, and a call after it is a call of its own. With nothing waiting, nothing changes.

## Parameters

None.

## Return value

None.

## Complexity

Constant: a load and a store.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    async::debounce d(1s, [] { println("saved"); });
    d();
    d.cancel();
    println("{}", d.pending());

    async::throttle t(1s, [] {});
    t();
    t();
    t.cancel();
    println("{}", t.pending());
}
```

Output:

```text
false
false
```

## See also

- [pending](pending.md): whether a call waits
- [sgcl::async::mixin::pacer\<D\>](README.md)
