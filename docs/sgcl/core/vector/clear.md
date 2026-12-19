[sgcl](../../README.md) › [core](../README.md) › [vector](README.md)

# sgcl::vector\<T\>::clear

```cpp
void clear() noexcept;
```

Destroys every element, from the last to the first; the size is 0 after. The buffer stays, with its capacity, for
the elements to come (except under deep nesting, see Notes).

## Parameters

None.

## Return value

None.

## Complexity

Linear in `size()`: one destructor per element; constant for elements without a destructor.

## Exceptions

None.

## Notes

The elements are destroyed at once, here, as `std::vector` destroys them, not later by the collector. A vector
that should also give its buffer back calls [shrink_to_fit](shrink_to_fit.md) after, or is assigned an empty
vector.

A `clear` of a vector whose element type has a destructor (other than a `tracked_ptr`) can run deep inside nested
destructions on one thread. The destruction that finds 16 container levels in progress starts the count again and
keeps a list. A `clear` 16 levels under it hands the buffer, detached, with its elements to that list. The capacity
is 0 after it, and those elements are destroyed after this call, before the outermost destructor or `clear` returns
([containers](../README.md)).

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

struct Noisy {
    int id;
    ~Noisy() {
        println("~{}", id);
    }
};

int main() {
    vector<Noisy> v;
    v.emplace_back(1);
    v.emplace_back(2);
    v.clear();
    println("size {}, capacity {}", v.size(), v.capacity());
}
```

Output:

```text
~2
~1
size 0, capacity 4
```

## See also

- [erase](erase.md): erases elements
- [shrink_to_fit](shrink_to_fit.md): replaces the buffer by one sized for the elements
- [sgcl::vector\<T\>](README.md)
