[sgcl](../../README.md) › [async](../README.md) › [stop_channel](README.md)

# sgcl::async::stop_channel::on_receive

```cpp
template<class F>
auto on_receive(F f) const noexcept(std::is_nothrow_move_constructible_v<F>);
```

A case of a [select](../select.md) served by the stop: `f()` runs in the select once the stop is requested, at once
when it has been. [stop_token::on_stop](../stop_token/on_stop.md) is the same case.

## How it works

The case counts itself on the stop's state when it is made and takes the count back when it is destroyed, with its
select: the source is held by its parent, and its parent by its own, for as long as the select may wait on it
([stop_source](../stop_source/README.md)), whichever case serves it. A select in a loop pays per round two atomic
counts and, when no other wait is on, two stores into the source's entry on its parent's list; it allocates nothing
for the hold. A case made on a source without a parent, or on one stopped already, holds
nothing.

## Parameters

| Parameter | Description |
|---|---|
| `f` | the body of the case, called with no argument |

## Return value

The case, an object of an unspecified type passed to [select](../select.md).

## Complexity

Constant.

## Exceptions

None, unless the move of `f` throws.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    async::stop_source source;
    async::stop_channel stop = source.token().channel();
    async::channel<int> numbers(1);
    numbers.send(5).wait();
    auto next = [&] {
        async::select(numbers.on_receive([](int n) { println("got {}", n); }),
                      stop.on_receive([] { println("stopped"); }))
            .wait();
    };
    next();
    source.request_stop();
    next();
}
```

Output:

```text
got 5
stopped
```

## See also

- [receive](receive.md): the wait for the stop alone
- [select](../select.md): the wait on several cases
- [sgcl::async::stop_channel](README.md)
