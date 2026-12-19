[sgcl](../../../README.md) › [core](../../README.md) › [mixin](../README.md)

# sgcl::mixin::container_ops\<D, T\>

```cpp
#include <sgcl/core/mixin/container_ops.h>   // or <sgcl/core.h>

namespace sgcl {
    inline constexpr size_t npos;             // the position that is no position (req.h)

    namespace mixin {
        template<class D, class T>
        class container_ops;
    }
}
```

`mixin::container_ops<D, T>` is the one provider of the families of the ranges — [enumerable](../../family/enumerable.md),
[bidirectional](../../family/bidirectional.md), [random_access](../../family/random_access.md),
[contiguous](../../family/contiguous.md), [sequence](../../family/sequence.md) and [ordered](../../family/ordered.md): it gives
a class, as members over its `begin()` and `end()`, the questions asked of the elements (is there one like this,
where, how many, the smallest), the order of the whole range (whether it is sorted, the searches that assume it is,
the sorting that makes it so) and the writes over every element (`fill`, `reverse`). `D` is the final class, `T`
its element type, what `begin()` gives: `class vector : public mixin::container_ops<vector<T>, T>`. It declares
nothing: a class says which families it belongs to in its `families` line, and a function asks
[req::declares](../../req/declares.md) ([the mixins](../README.md)). Every container of the library that iterates
derives it, from `vector` to `sorted_map`, `immutable::list`, `slice`, `range` and the [runes](../../runes/README.md)
of a text; a class of your own does by deriving from it, declaring its families and giving `begin()` and `end()`.

What `std` gives as free algorithms over a pair of iterators (`std::ranges::find`, `count_if`, `min_element`,
`sort`, `binary_search`, `fill`) and Go as functions of its `slices` package is here a member of every range:
`v.contains(x)`, `v.count_of(pred)`, `v.min()`, `v.sort()`, `v.lower_bound(x)`. A search that finds nothing
returns `npos`, the position that is no position (`index_of`, `last_index_of`, `find_index`, `sorted_index_of`),
or a null pointer (`find_if`; on a range of values, an empty `optional`).

## Rules

- Every condition is on a method, never on the class, and is asked at the call: a `vector<T>` whose `T` has
  neither `==` nor `<` exists, `v.exists(pred)` is there and `v.contains(x)` is not. `contains`, `index_of` and
  `last_index_of` exist for `req::equatable` elements (`==`); `min()`, `max()`, `is_sorted()`, `binary_search`,
  `sorted_index_of`, `lower_bound` and `upper_bound` without a comparator for `req::comparable` ones (`<=>` or
  `<`); the forms with a predicate, a comparator or a key ask nothing of the element.
- **The order without a comparator is [sgcl::less](../../less/README.md).** `min`, `max`, `is_sorted`, the binary
  searches and the sorts compare by `sgcl::less<>` where no comparator is given: every type by its `<`, a `char`
  as an `unsigned char`, so that a `vector<char>` orders the same on every platform, as text does.
- **The sorts and the writes ask the families.** `sort`, `sort_by` and `stable_sort` exist only on a class that
  declares that its elements can be written, [family::sequence](../../family/sequence.md), and whose iterator is random
  access; `fill` on a class that declares `family::sequence`; `reverse` on one that declares it and whose
  iterator is bidirectional. A class of the program with writable iterators and no `family::sequence` in its line
  has no `sort`, `fill` or `reverse`: the declaration says, not the iterators. An immutable container is ordered
  without being sorted in place; a `slice<const T>` has the questions and the searches and no write.
- **The searches of a sorted range need a walk that can be sorted.** `binary_search`, `sorted_index_of`,
  `lower_bound` and `upper_bound`, every form of each, do not exist on a class that names a `hasher`: a class that
  names one walks a hash table, as the hash containers of the library do ([set](../../set/README.md),
  [multiset](../../multiset/README.md), [map](../../map/README.md), [multimap](../../multimap/README.md),
  [ordered_set](../../ordered_set/README.md), [ordered_map](../../ordered_map/README.md), `immutable::set`,
  `immutable::map`), and no program orders that walk, or, in the ordered ones, it is the order of insertion, never a
  sorted one the container keeps; the searches would answer wrong without a word, so a call does not compile. The
  same holds for a class of the program that derives the provider and names a `hasher`; every other class has the
  four, and `is_sorted` stays on every class. A program that comes from `std::set` or `std::map` and asks
  `lower_bound` wants [sorted_set](../../sorted_set/README.md) or [sorted_map](../../sorted_map/README.md), or
  [flat_set](../../flat_set/README.md) and [flat_map](../../flat_map/README.md), whose own `lower_bound` and
  `upper_bound` go by the key; on a hash container the question is `contains` or `find`.
- **The path is chosen by the iterator**, never by a chain of bases: `last_index_of` walks from the back and
  stops at the first hit where the iterator is bidirectional (a `list`, a `vector`, a `sorted_set`, the runes of a
  text), and walks the whole range otherwise (a `forward_list`); the binary searches take O(log n) comparisons on
  any range, and O(log n) steps of the iterator on a random-access range, O(n) steps on a list.
- `min` and `max` on an empty range are undefined, as `front()` is; nothing is checked. They return a reference
  into the range, or a value where the iterator gives values (`range(n)`, the runes).
- **A container with a better answer hides the provider's** with a method of the same name, and hides every
  overload of it: a set or a map asks `contains` by the key; the sorted and the flat sets and maps have `min`,
  `max`, `lower_bound` and `upper_bound` of their own, by the key, down the tree or over the vector; `list` and
  `forward_list` have `sort` and `reverse` of their own, on the nodes; a slice of characters has the `contains`
  of a text. A class that derives the provider has every member whose conditions its elements and iterators meet,
  listed on its page or not: a hash set has `is_sorted()` of its walk, which says nothing a hash set promises.
- Each member is noexcept as far as what it calls is: the element's `==` or `<`, the function given and its copy,
  and for the sorts the element's moves and swaps.
- The provider holds no state and nothing virtual: a container's size is its own. Its default constructor is
  public, so an aggregate class of the program initializes its base with braces; its copy constructor and
  assignment are protected, so it is never taken by value. Its own type compares equal to itself, so a defaulted
  `==` or `<=>` of a class of the program, which compares its base subobjects, works beside it.
- The one check the provider makes of the class is that it gives `begin()` and `end()`, at the first member used,
  where the class is complete; the message names the contract of `family::enumerable`. It is not made in the
  constructor: a constructor with a body would take from `array<T, N>` its trivial default construction, and a
  check in a `constexpr` constructor would refuse a class that defines a constructor in its body before a `begin()`
  whose return type it deduces (`txt::bidi_runs`).
- Thread safety is the container's: the members read and write the elements as the algorithms do.

## Template parameters

| Parameter | Description |
|---|---|
| `D` | The final class, which derives the provider and names itself as the first argument. It gives `begin()` and `end()`, const and, for the sorts and the writes, non-const, over its elements. |
| `T` | The element type: what `D`'s `begin()` gives, its `value_type`. Named by the class because `D` is not complete when the base is instantiated; a condition on `T` is checked at the call of the member that needs it, never when the class is instantiated. |

## Member types

| Type | Definition |
|---|---|
| `found<It>` | what [find_if](find_if.md) gives for the class's iterator `It`: a pointer to the element (`T*`, or `const T*` through a const iterator), or, where `It` gives values rather than elements (`range(n)`, the [runes](../../runes/README.md) of a text), the value found in an `optional` of the iterator's value type (`optional<int>`, `optional<char32_t>`) |

## Member functions

| Function | Description |
|---|---|
| `(constructor)` | the default constructor, public: a class of the program initializes its base with braces |
| `(copy constructor)`, `operator=` | protected: the provider is never taken by value |

#### Lookup

| Function | Description |
|---|---|
| [contains](contains.md) | checks whether an element is equal to a value |
| [index_of](index_of.md) | the position of the first element equal to a value |
| [last_index_of](last_index_of.md) | the position of the last element equal to a value, from the back where the iterator walks back |
| [find_if](find_if.md) | a pointer to the first element the predicate accepts |
| [find_index](find_index.md) | the position of the first element the predicate accepts |

#### Predicates

| Function | Description |
|---|---|
| [exists](exists.md) | checks whether the predicate accepts some element |
| [all](all.md) | checks whether the predicate accepts every element |
| [count_of](count_of.md) | the number of elements the predicate accepts |

#### Minimum and maximum

| Function | Description |
|---|---|
| [min](min.md) | the smallest element |
| [max](max.md) | the largest element |

#### Visiting

| Function | Description |
|---|---|
| [for_each](for_each.md) | calls a function with every element |

#### Sorting

| Function | Description |
|---|---|
| [is_sorted](is_sorted.md) | checks whether the elements are sorted |
| [sort](sort.md) | sorts the elements, where the class declares `sequence` and its iterator is random access |
| [sort_by](sort_by.md) | sorts the elements by a key taken from each |
| [stable_sort](stable_sort.md) | sorts the elements, keeping the order of equivalent ones |

#### Binary search

| Function | Description |
|---|---|
| [binary_search](binary_search.md) | checks whether a sorted range holds a value, not on a class that names a `hasher` |
| [sorted_index_of](sorted_index_of.md) | the position of a value in a sorted range, not on a class that names a `hasher` |
| [lower_bound](lower_bound.md) | the first element not less than a value, not on a class that names a `hasher` |
| [upper_bound](upper_bound.md) | the first element greater than a value, not on a class that names a `hasher` |

#### Modifiers

| Function | Description |
|---|---|
| [fill](fill.md) | assigns a value to every element, where the class declares `sequence` |
| [reverse](reverse.md) | reverses the order of the elements, where the class declares `sequence` and its iterator is bidirectional |

## Non-member functions

| Function | Description |
|---|---|
| `operator==`, `operator<=>` | two providers of one type, always equal: what a defaulted comparison of a class of the program compares its base by; the operators of two containers are [mixin::comparable](../comparable/README.md)'s |

## Example

A class of the program joins by its `families` line, derives the provider for the members and gives `begin()`
and `end()`. Here a ring of the last N values over a managed buffer, whose `count_of`, `contains`, `max`, `sort`
and `for_each` come from the provider on `begin()`, `end()` and `size()` alone.

```cpp
#include <sgcl/core.h>
#include <sgcl/immutable.h>
#include <sgcl/io.h>

using namespace sgcl;

template<class R>
concept sorts_in_place = requires(R r) { r.sort(); };

template<class T, size_t N>
class ring
: public mixin::container_ops<ring<T, N>, T> {
public:
    using families = sgcl::families<family::contiguous<T>, family::sequence<T>, family::ordered<T>>;

    void push(const T& value) {
        if (_values.size() < N) {
            _values.push_back(value);
        } else {
            _values[_next] = value;
        }
        _next = (_next + 1) % N;
    }

    auto begin() { return _values.begin(); }
    auto end() { return _values.end(); }
    auto begin() const { return _values.begin(); }
    auto end() const { return _values.end(); }
    size_t size() const { return _values.size(); }

private:
    vector<T> _values;
    size_t _next = 0;
};

int main() {
    ring<int, 4> last;
    for (int x : {3, 9, 1, 7, 5}) {
        last.push(x);  // the fifth overwrites the first
    }
    println("{} {} {}", last.count_of([](int x) { return x % 2 != 0; }), last.max(), last.contains(3));
    last.sort();
    last.for_each([](int x) { print("{} ", x); });
    println();

    // the sorts ask for the declaration: a slice of const elements and an
    // immutable vector are ordered, not sorted in place
    println("{} {} {}", sorts_in_place<ring<int, 4>>, sorts_in_place<slice<const int>>,
            sorts_in_place<immutable::vector<int>>);
}
```

Output:

```text
4 9 false
1 5 7 9 
true false false
```

## See also

- [req::declares](../../req/declares.md): how a function takes a member of a family, and how a test checks one
- [the families](../../family/README.md): `enumerable`, `bidirectional`, `random_access`, `contiguous`, `sequence`,
  `ordered`, what each asks of the class
- [mixin::comparable](../comparable/README.md): `==` and `<=>` of two containers;
  [sgcl::less](../../less/README.md): the order the members use without a comparator
- [the mixins](../README.md)
- `tests/core/mixin.cpp`, `tests/core/families_containers.cpp`, `tests/containers/mixins.cpp`
