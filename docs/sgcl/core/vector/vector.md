[sgcl](../../README.md) › [core](../README.md) › [vector](README.md)

# sgcl::vector\<T\>::vector

```cpp
vector() noexcept;                                                            // (1)
explicit vector(size_type count);                                             // (2)
vector(size_type count, const T& value);                                      // (3)
template<std::input_iterator InputIt> vector(InputIt first, InputIt last);    // (4)
template<std::ranges::input_range R> vector(from_range_t, R&& r);             // (5)
vector(std::initializer_list<T> ilist);                                       // (6)
vector(const vector& other);                                                  // (7)
vector(vector&& other) noexcept;                                              // (8)
```

Constructs a vector from one of the sources below.

1. An empty vector. Nothing is allocated.
2. `count` value-initialized elements. For elements whose value-initialized form is all zero bits (`int`,
   `tracked_ptr`, a struct of them) the buffer is zeroed and no constructor runs.
3. `count` copies of `value`.
4. The elements of the range `[first, last)`. A forward range is counted first and the buffer allocated once; a
   single-pass range is appended element by element.
5. The elements of the range `r`, each made from what the range gives: the pieces of a string, a view, another
   container. Its one spelling is C++23's, `vector(from_range, r)`: a range given without the tag does not compile.
   Takes part when the elements of `r` convert to `T` implicitly, so a `vector<int>` makes no `vector<vector<int>>`,
   which the explicit constructor from a count would take element by element; a container of the same type is a range
   like another here, its elements copied. The end of `r` may be a sentinel of another type than its iterator (a
   [generator](../generator/README.md), `views::take` of an unbounded range): a sized or forward range is counted
   first and taken at once, any other appended element by element.
6. The elements of `ilist`.
7. A copy of `other`, in a buffer of its own.
8. Takes the buffer of `other` over; `other` is empty after.

## Parameters

| Parameter | Description |
|---|---|
| `count` | the number of elements |
| `value` | the value the elements are copied from |
| `first`, `last` | the range the elements are copied from |
| `r` | the range the elements are made from |
| `ilist` | the list the elements are copied from |
| `other` | the vector the elements are copied or taken from |

## Complexity

- (1) Constant.
- (2) Linear in `count`; constant for elements that are all zero bits.
- (3) Linear in `count`.
- (4) Linear in the distance between `first` and `last`.
- (5) Linear in the size of `r`.
- (6) Linear in the size of `ilist`.
- (7) Linear in `other.size()`.
- (8) Constant.

## Exceptions

- `length_error` when the number of elements is above `max_size()`.
- What the constructor of `T` throws.

When an element's constructor throws, the elements built before it are destroyed and the exception propagates:
no constructor leaves elements alive and unaccounted.

## Notes

The buffer is on the managed heap. A move (8) takes it over without touching an element, as `std::vector` does;
nothing is copied and nothing is freed.

The capacity after (2)–(7) may be above the number of elements: it is what the size class of the buffer holds
([reserve](reserve.md)).

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <list>

using namespace sgcl;

int main() {
    vector<int> empty;
    vector<int> zeros(3);
    vector<string> words(2, "hi");
    vector digits = {1, 2, 3};

    std::list<double> halves = {0.5, 1.5};
    vector from_list(halves.begin(), halves.end());  // deduced: vector<double>

    vector<string> pieces(from_range, string("a,b,c").split(','));
    vector copy = digits;
    vector taken = std::move(digits);

    println("{} {} {} {}", empty, zeros, words, from_list);
    println("{} {} {} {}", pieces, copy, taken, digits.size());
}
```

Output:

```text
[] [0, 0, 0] ["hi", "hi"] [0.5, 1.5]
["a", "b", "c"] [1, 2, 3] [1, 2, 3] 0
```

## See also

- [operator=](operator_assign.md), [assign](assign.md): replace the contents of a vector
- [reserve](reserve.md): a buffer for the elements to come
- [sgcl::vector\<T\>](README.md)
