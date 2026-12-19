[sgcl](../../README.md) › [async](../README.md) › [watch](README.md)

# sgcl::async::watch\<T\>::version

```cpp
uint64_t version() const noexcept;
```

The version of the newest value: the number of values sent after the first. Every [send](send.md) and every
[update](update.md) that publishes adds one; the [close](close.md) adds none.

## Parameters

None.

## Return value

The version of the newest value, 0 for the first.

## Complexity

Constant: one atomic load.

## Exceptions

None.

## Notes

In a destructor the collector runs (a member of garbage, a local of an abandoned task), on a watch that dies in the
same sweep, `version()` gives 0: nothing of its state is read ([the rules of core](../../core/README.md#the-rules),
rule 5).

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    async::watch<int> w;
    println("{}", w.version());
    w.send(1);
    w.update([](int& v) { v += 1; });
    w.close();
    println("{}", w.version());
}
```

Output:

```text
0
2
```

## See also

- [version](../watch-receiver/version.md): the version a receiver has seen
- [sgcl::async::watch\<T\>](README.md)
