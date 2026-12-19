[sgcl](../../../README.md) › [core](../../README.md) › [mixin](../README.md)

# sgcl::mixin::comparable\<D, T\>

```cpp
#include <sgcl/core/mixin/comparable.h>   // or <sgcl/core.h>

namespace sgcl::mixin {
    template<class D, class T>
    class comparable;
}
```

`mixin::comparable<D, T>` gives a class `==` and `<=>` between two of its values — equal when they hold equal
elements in the same order, ordered lexicographically by the elements, what the operators are on the standard
sequences and the sorted associative containers — so that its values satisfy
[req::equatable](../../req/equatable.md) and [req::comparable](../../req/comparable.md) when their elements do. `D`
is the final class, `T` its element type: `class vector : public mixin::comparable<vector<T>, T>`. It is a provider
of shared code and serves no family ([the families](../../family/README.md)): comparison is structural, asked of the
value itself ([the mixins](../README.md)). `!=`, `<`, `<=`, `>` and `>=` follow from the two.

Every sequence of core derives it (`vector`, `array`, `dynamic_array`, `inplace_vector`, `deque`, `list`,
`forward_list`), the sorted and the flat sets and maps, `range`, a `slice` of elements that are not characters,
and `immutable::vector` and `immutable::list`, whose `==` of their own (a version and its copy are equal at once)
wins over the provider's. A container whose iteration order is no value does not derive it: the hash containers
(`map`, `set` and the others) compare with an `==` of their own, the same elements in any order, and have no
`<=>`. A slice of characters does not either: it compares as text, by the operators of
[mixin::text](../text/README.md), bytes as `unsigned char`.

## Rules

- **Each operator exists only for elements that compare**, asked at the call: `==` for `req::equatable`
  elements, `<=>` for `req::comparable` ones, by their `<=>` or, for elements with `<` alone, by a weak ordering
  built from it, as the standard containers do (synth-three-way). A `vector<point>` for a `point` without `==`
  has no `==` either, and exists all the same.
- **The category of `<=>` is the element's**, computed from the element type:

  | Elements | `a <=> b` |
  |---|---|
  | `int` and the other integers | `std::strong_ordering` |
  | `char` | `std::strong_ordering`, two `char`s compared as `unsigned char`: the order of [sgcl::less](../../less/README.md), the same on every platform |
  | `double`, `float` | `std::partial_ordering`; `unordered` when a NaN is met |
  | a type with `<` alone | `std::weak_ordering` |
  | a type of the program with its own `<=>` | what it declares |
  | a type that holds a container of itself (a tree whose node holds a `vector` of nodes) | what its own `<=>` declares, which it declares with an explicit category, never `auto`, as with `std` |

  A type that holds a container of itself declares its comparison with an explicit category because the
  category of the container's `<=>` is taken from the type, not from a body that would have to call it. GCC
  refuses such a type today, the constraint on the element depending on itself; the platform matrix will say.
- **The class's own operator wins.** The operators are templates of the class's own type, deduced from both
  sides and required to be `D` itself, so a non-template `==` or `<=>` the class defines is the better candidate
  by overload resolution: `immutable::vector`'s `==` with its same-trie shortcut runs beside this provider's
  `<=>`. For the same reason a class derived from a container of the library compares through no operator of
  the base: nothing is gained silently, and such a class defines its own comparison or has none.
- **Not noexcept**, even for elements whose comparison is, as the operators of the standard containers are not: a
  value whose defaulted `==` compares a container of itself would need its own exception specification to
  compute this one's, and would not compile.
- The provider's own type compares equal to itself, so a defaulted `==` or `<=>` of a class of the program,
  which compares its base subobjects, works beside it. The provider holds no state; its default constructor is
  public, its copy constructor and assignment protected.
- Thread safety is the container's: the operators read the elements as `std::equal` and
  `std::lexicographical_compare_three_way` do.
- **The families it looks at.** None: it calls the class's own members by name, whatever else the class declares.

## Template parameters

| Parameter | Description |
|---|---|
| `D` | The final class, which derives the provider and names itself as the first argument. It gives `begin()` and `end()`, const, over its elements, and `size()` where it knows its size. |
| `T` | The element type, what `D`'s `begin()` gives. A condition on `T` is checked at the call of an operator, never when the class is instantiated. |

## Member functions

| Function | Description |
|---|---|
| `(constructor)` | the default constructor, public: a class of the program initializes its base with braces |
| `(copy constructor)`, `operator=` | protected: the provider is never taken by value |

## Non-member functions

| Function | Description |
|---|---|
| [operator==, operator\<=\>](operator_cmp.md) | compare two values by their elements: equal elements in the same order, the lexicographic order |

## Example

A class of your own declares its families in one line, derives the providers whose members it wants — two
arguments each, the final class and the element type — and gives `begin()` and `end()`; the functions over the
families see it as they see `vector`. The library writes the bases one per line, in alphabetical order of the
provider's name, so that a reader finds one in a fixed place and a list never has to say why it is ordered as it
is:

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <compare>
#include <type_traits>

using namespace sgcl;

template<class T>
class series
: public mixin::comparable<series<T>, T>
, public mixin::container_ops<series<T>, T> {
public:
    using families = sgcl::families<family::contiguous<T>, family::sequence<T>, family::ordered<T>>;

    void add(T value) { _values.push_back(value); }
    auto begin() { return _values.begin(); }
    auto end() { return _values.end(); }
    auto begin() const { return _values.begin(); }
    auto end() const { return _values.end(); }
    size_t size() const { return _values.size(); }

private:
    vector<T> _values;
};

int main() {
    series<int> s;
    for (int x : {4, 1, 3}) {
        s.add(x);
    }
    s.sort();
    println("{} {} {}", s.max(), s.contains(3), s.is_sorted());

    series<int> t = s;
    t.add(0);
    println("{} {} {}", s < t, s == t, s == s);
    println("{} {}", req::equatable<series<int>>, req::comparable<series<int>>);
    println("{}", std::is_same_v<decltype(s <=> t), std::strong_ordering>);
}
```

Output:

```text
4 true true
true false true
true true
true
```

## See also

- [req::equatable](../../req/equatable.md), [req::comparable](../../req/comparable.md): a value with `==`, a value
  with an order: what this provider gives, and what its operators ask of the elements
- [req::declares](../../req/declares.md): how a function takes a member of a family
- [mixin::container_ops](../container_ops/README.md): the members of a range, derived beside this provider;
  [sgcl::less](../../less/README.md): the order of a `char`
- [the mixins](../README.md), [the families](../../family/README.md)
- `tests/core/mixin.cpp`, `tests/core/families_containers.cpp`
