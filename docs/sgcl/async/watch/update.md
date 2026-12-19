[sgcl](../../README.md) › [async](../README.md) › [watch](README.md)

# sgcl::async::watch\<T\>::update

```cpp
template<class F>
bool update(F f) const;
```

Publishes a changed copy of the value: `f` gets a copy of the newest value as `T&` and changes it, and the copy is
put in the cell as the next version, with the receivers that wait woken, as [send](send.md) does. An `f` that returns
a `bool` says with `false` that it changed nothing, and then nothing is published.

The copy is put in only if the cell still holds the value it was made from. When another send came first, a fresh
copy of the newer value is made and `f` is called again on it: no change is lost when several threads update at once,
and `f` must be one that can run more than once (Go's `atomic.Value` asks the same of a compare-and-swap loop).

## Parameters

| Parameter | Description |
|---|---|
| `f` | the change: `void(T&)`, or `bool(T&)` that says whether it changed the value |

## Return value

`true` when a version was published; `false` when `f` returned `false`, or the watch is closed.

## Complexity

One copy of `T`, one managed object and a compare-exchange per try; one try when nobody else sends.

## Exceptions

- `std::system_error` when the update wakes a waiting task and the wake starts the scheduler's workers, one of which
  cannot be started. The value is published all the same.
- What the copy constructor of `T` and `f` throw. The cell is left as it was.

## Notes

In a destructor the collector runs (a member of garbage, a local of an abandoned task), on a watch that dies in the
same sweep, `update(f)` gives `false` without calling `f`: nothing of its state is read ([the rules of
core](../../core/README.md#the-rules), rule 5).

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

struct health {
    int failures = 0;
    bool up = true;
};

int main() {
    async::watch<health> state;
    for (int i : range(3)) {
        state.update([](health& h) { h.up = ++h.failures < 2; });
    }
    println("{} {} {}", state.load()->failures, state.load()->up, state.version());
    bool published = state.update([](health& h) {
        if (!h.up) {
            return false;  // already down: no new version
        }
        h.up = false;
        return true;
    });
    println("{} {}", published, state.version());
}
```

Output:

```text
3 false 3
false 3
```

## See also

- [send](send.md): a value replaced as a whole
- [update](../../concurrent/copy_on_write/update.md): the same on a [copy_on_write](../../concurrent/copy_on_write/README.md)
- [sgcl::async::watch\<T\>](README.md)
