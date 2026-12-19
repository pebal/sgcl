[sgcl](../../README.md) › [core](../README.md) › [weak_ptr](README.md)

# sgcl::weak_ptr\<T\>::expired

```cpp
bool expired() const noexcept;
```

Checks whether the object is dead or there is none: the cell has expired, a cycle having found the object
unreachable and settled, so the object is destroyed or about to be by that cycle's sweep. When it is `true`,
[lock](lock.md) returns null, for good.

## Parameters

None.

## Return value

`true` when the cell has expired or there is none, `false` otherwise; once `true`, `true` for good. `false` says
less: the object may be unreachable already, and `lock()` may return null.

## Complexity

Constant.

## Exceptions

None.

## Notes

The other way round is not guaranteed: an object found unreachable stays in the cell until the cycle settles, so
`expired()` may be `false` for an object nothing reaches any more, and for one a cycle has blocked while another
`lock()` takes it back, when `lock()` returns null and the object lives on. For a decision that needs the object,
`lock()` and test the result; to tell a null that is final from one that is not, ask `expired()` after it.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    weak_ptr<int> weak;
    {
        tracked_ptr number = make_tracked<int>(1);
        weak = number;
        println("{}", weak.expired());
    }
    collector::force_collect(true);  // optional, for the demonstration: the next cycle expires it anyway
    println("{} {}", weak.expired(), weak.lock() == nullptr);
    println("{}", weak_ptr<int>().expired());
}
```

Output:

```text
false
true true
true
```

## See also

- [lock](lock.md): the object as a `tracked_ptr`
- [collector](../collector/README.md): `force_collect`
- [sgcl::weak_ptr\<T\>](README.md)
