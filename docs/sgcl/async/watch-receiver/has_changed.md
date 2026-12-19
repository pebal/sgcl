[sgcl](../../README.md) › [async](../README.md) › [watch](../watch/README.md) › [receiver](README.md)

# sgcl::async::watch\<T\>::receiver::has_changed

```cpp
bool has_changed() const noexcept;
```

Checks whether a version newer than the one seen is there: whether [changed](changed.md) would end at once with
`true`. Nothing is marked.

## Parameters

None.

## Return value

`true` when the newest version is not the one seen.

## Complexity

Constant: one atomic load.

## Exceptions

None.

## Notes

In a destructor the collector runs (a member of garbage, a local of an abandoned task), on a watch that dies in the
same sweep, `has_changed()` gives `false`: nothing of its state is read ([the rules of
core](../../core/README.md#the-rules), rule 5).

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    async::watch<int> w;
    async::watch<int>::receiver r = w.subscribe();
    println("{}", r.has_changed());
    w.send(1);
    println("{}", r.has_changed());
    r.load();
    println("{}", r.has_changed());
}
```

Output:

```text
false
true
false
```

## See also

- [changed](changed.md): the wait for a change
- [version](version.md): the version seen
- [sgcl::async::watch\<T\>::receiver](README.md)
