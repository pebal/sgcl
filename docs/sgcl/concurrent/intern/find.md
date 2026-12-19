[sgcl](../../README.md) › [concurrent](../README.md) › [intern](README.md)

# sgcl::concurrent::intern\<T, Hash, KeyEqual\>::find

```cpp
handle find(const T& value) const noexcept;                      // (1)
template<class K> handle find(const K& value) const noexcept;    // (2)
```

Returns the canonical object of `value` when one is alive, and never makes one.

1. Looks up `value`.
2. Looks up a value of another type, with no `T` built for the search: a `string_view` or a literal for a pool of
   strings. Takes part only when `Hash` and `KeyEqual` both have `is_transparent`.

## How it works

The walk of [of](of.md#how-it-works), and nothing after it: the value's hash is computed once, and one walk goes from
the dummy node of the hash's bucket over the entries of that hash, each entry met locked once, into the handle `find`
hands back, and the object it locked to compared with `value`. The first live object equal to it is the answer; an
entry whose object has died locks to nothing and is passed over, so it is not found, even before a sweep drops it.
Nothing is allocated and nothing in the table is written, but for the bucket's dummy node when the bucket has none
yet. The cost is the value's hash, the walk and a comparison of the contents for each live entry of that hash; for a
string, the hash and the comparison of its characters, linear in its length.

## Parameters

| Parameter | Description |
|---|---|
| `value` | the value to look up |

## Return value

The canonical object, or a null handle when there is no live one: a null `tracked_ptr<const T>`, or the empty
string for a pool of strings.

## Complexity

Constant on average: a search of the hash set.

## Exceptions

None.

## Notes

Lock-free, not wait-free: a link it follows is read again while another thread changes that very link. It writes
nothing of the pool but the dummy of the value's bucket when it has none, which the first lookup in a bucket makes
(lock-free, as in [set](../set/find.md)), and beside that only the collector's words, the thread's own hazard
pointer and the barrier of the pointers it copies: a reader that asks whether a value is known costs the other threads
nothing.

## Example

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    concurrent::intern<int> numbers;
    tracked_ptr<const int> seven = numbers.of(7);
    println("{} {}", numbers.find(7) == seven, numbers.find(8) == nullptr);

    concurrent::intern<string> names;
    string ada = names.of("Ada");
    println("{} {}", names.find("Ada").object() == ada.object(), names.find("Grace").empty());
    println("{}", names.size());
}
```

Output:

```text
true true
true true
1
```

## See also

- [of](of.md): the canonical object, made when there is none
- [sgcl::concurrent::intern\<T, Hash, KeyEqual\>](README.md)
