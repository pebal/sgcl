[sgcl](../../README.md) › [core](../README.md) › [req](README.md)

# sgcl::req::declares

```cpp
#include <sgcl/core/family.h>   // or <sgcl/core.h>

namespace sgcl::req {
    template<class T, class F>
    concept declares;  // T lists the family F, directly or by implication, and meets F's contract
}
```

`T` is a member of the family `F` ([the families](../family/README.md)): `T` lists `F` in its own
`using families = sgcl::families<…>;` or in `sgcl::family_traits<T>::families` — directly, or through what a
listed tag implies, transitively (`contiguous<T>` ⇒ `random_access<T>` ⇒ `bidirectional<T>` ⇒ `enumerable<T>`;
`sequence<T>`, `ordered<T>`, `lookup<T>`, `immutable<T>` ⇒ `enumerable<T>`) — and `T` meets `F`'s contract, the
members the family requires of the full class. A `const`, a `volatile` or a reference on `T` is dropped first.
The answer is nominal: a `std::vector` has `begin()` and `end()` and declares nothing, so it is not
`req::declares<std::vector<int>, family::enumerable<>>`; a class that lists `family::error` without a
`message()` is not `req::declares<…, family::error>` either, since it lists what it does not honour.

Written in the abbreviated form it is the parameter of a function over any member of a family, the full class
and never a provider: `const req::declares<family::enumerable<>> auto& r` where the function reads,
`req::declares<family::sequence<>> auto& r` where it writes, and by value where the function keeps the object (a
sink, a coroutine). In the body the function calls the contract's and the provider's members by name, `r.begin()`,
`r.count_of(pred)`, and the class's own method is the one that runs. A function that needs two families takes
their conjunction, `requires req::declares<C, family::ordered<>> && req::declares<C, family::sequence<>>`. A
test checks membership with `static_assert(req::declares<T, F>)` and its negation for a type outside the family.

The kinded form: a family of containers carries its element type, and `family::contiguous<char>` holds only for
a contiguous range of `char` — a `string_slice`, not a `vector<int>` — while `family::contiguous<>`, asked
without the kind, holds for every element type. The kind is the element type the iterator of `begin()` gives
(`std::iter_value_t`); of `container_adapter` the `value_type`, of `weak_container` the `key_type`.
`family::error` has no kind.

## Satisfied by

- every class of core with a `families` line, for every family it lists and every family those imply
  ([what each class of core declares](../family/README.md#what-each-class-declares)): `vector<int>` for
  `family::contiguous<>`, `family::contiguous<int>`, `family::random_access<>`, `family::bidirectional<>`,
  `family::enumerable<>`, `family::sequence<>` and `family::ordered<>`; `map<K, V>` for `family::lookup<>` and
  `family::enumerable<>`; `queue<T>` for `family::container_adapter<>`; `weak_set<T>` for
  `family::weak_container<>`; `number_error` for `family::error`; `string` for `family::text`, `family::bytes`
  (implied) and `family::contiguous<char>`; `vector<byte>` for `family::bytes` and `family::elements<byte>`
  ([the data families](../family/text.md));
- a class of the program's with the line and the contract: a `ring` with
  `using families = sgcl::families<family::contiguous<int>>;`, `begin()`, `end()` and `size()`;
- a type the program cannot change, declared through a specialization of `family_traits`;
- a class derived from a member, which finds the member's line and meets the contract itself.

Not by a type that declares nothing (`std::vector<int>`, `int`, a class with the right members and no line); not
by a class that lists a family and lacks its contract; not by `vector<int>` for `family::contiguous<char>`, the
wrong kind; not by `vector<int>` for `family::lookup<>`, a family it does not list.

## Notes

A class with two bases that each carry a `families` line — `struct both : vector<int>, list<int> {}` — writes a
line of its own, whatever the two lists: its `families` is ambiguous, and the first `req::declares` asked of it
is a hard error, "`families` is ambiguous between the bases, or is not a type alias: declare `using families =
sgcl::families<…>;` in the class" (clang alone accepts two bases with the same list and no line; GCC refuses the
lookup, as the language says). The same error names the other cause: in a class that declares, `families` is
the alias and nothing else, so a field or a function of that name is refused too. The one blind spot: the
ambiguity is found by deriving a probe from the class, which a `final` class refuses, so a `final` class whose
two bases disagree is a silent non-member of every family, with no diagnostic. A `families` that is not an
`sgcl::families<…>` is a hard error as well.

Every answer is computed at compile time, and the declaration costs nothing at run time: it is an alias, not a
base.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <vector>

using namespace sgcl;

// A ring of the last values, the program's own range: it declares its
// families in one line and derives the providers whose members it wants
class ring
: public mixin::container_ops<ring, int> {
public:
    using families = sgcl::families<family::contiguous<int>, family::ordered<int>>;

    void add(int x) { _values[_next++ % 3] = x; }
    const int* begin() const noexcept { return _values.data(); }
    const int* end() const noexcept { return _values.data() + 3; }
    size_t size() const noexcept { return 3; }

private:
    array<int, 3> _values = {};
    size_t _next = 0;
};

// Any range of the library: what the parameter says is what the body uses
size_t count_odd(const req::declares<family::enumerable<>> auto& r) {
    return r.count_of([](int x) { return x % 2 != 0; });
}

// A contiguous range of char, by its kind: a string_slice and not a vector<int>
size_t letters(const req::declares<family::contiguous<char>> auto& text) {
    return text.size();
}

int main() {
    vector numbers = {1, 2, 3};
    ring last;
    for (int x : {4, 5, 6, 7}) {
        last.add(x);
    }
    println("{} {} {}", count_odd(numbers), count_odd(last), count_odd(range(10)));
    string hello = "hello";
    println("{} {}", last.max(), letters(hello.as_slice()));

    println("{} {}", req::declares<vector<int>, family::contiguous<int>>,
            req::declares<vector<int>, family::contiguous<char>>);
    println("{} {}", req::declares<std::vector<int>, family::enumerable<>>,
            req::declares<ring, family::random_access<>>);
}
```

Output:

```text
2 2 5
7 5
true false
false true
```

## See also

- [the families](../family/README.md): the tags, their contracts and implications, `families` and `family_traits`
- [the mixins](../mixin/README.md): the providers of a family's shared code
- [sgcl::req](README.md)
