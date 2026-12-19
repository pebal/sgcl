[sgcl](../../README.md) › [core](../README.md) › [box_ptr](README.md)

# sgcl::box_ptr\<T\>::get

```cpp
element_type* get() const noexcept;
```

Returns the raw pointer: the `get()` of the `tracked_ptr` it holds its object by, one indirection away in
unmanaged memory.

## Parameters

None.

## Return value

The address the `box_ptr` holds, null for a null `box_ptr`.

## Complexity

Constant.

## Exceptions

None.

## Notes

A raw pointer keeps nothing alive by itself: it is valid while the `box_ptr`, or anything else, keeps its target
([The rules](../README.md#the-rules), 3).

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

struct Counter {
    int hits = 0;
};

void hit(Counter* counter) {
    ++counter->hits;
}

int main() {
    box_ptr<Counter> counter = make_tracked<Counter>();
    hit(counter.get());
    hit(counter.get());
    println("{} {}", counter->hits, box_ptr<Counter>().get() == nullptr);
}
```

Output:

```text
2 true
```

## See also

- [operator\*, operator->](operator_deref.md): the object
- [ptr, operator tracked_ptr\<T\>&](ptr.md): the `tracked_ptr` the object is held by
- [sgcl::box_ptr\<T\>](README.md)
