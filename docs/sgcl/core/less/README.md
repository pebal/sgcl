[sgcl](../../README.md) › [core](../README.md)

# sgcl::less\<T\>

```cpp
#include <sgcl/core/less.h>   // or <sgcl/core.h>

namespace sgcl {
    template<class T = void>
    struct less;          // std::less<T>, but a char compared as an unsigned char

    template<>
    struct less<char>;    // two chars as unsigned chars

    template<>
    struct less<void>;    // transparent: any two values by <, two chars as unsigned chars
}
```

`sgcl::less<T>` is the order the library puts on elements and keys: `std::less<T>` for every type but `char`, and
for `char` the order of `unsigned char`, as `char_traits<char>` orders text, so that a `vector<char>`, a
`sorted_set<char>` or a slice of characters orders the same on every platform, whatever the sign of its `char`
there (signed on x86-64 and on Apple's arm64, unsigned on Linux's arm64). `std::less<char>` orders by the platform's
`char`, and so does `std::vector<char>`.

It is the default `Compare` of every ordered container of the library — [sorted_set](../sorted_set/README.md),
[sorted_multiset](../sorted_multiset/README.md), [sorted_map](../sorted_map/README.md),
[sorted_multimap](../sorted_multimap/README.md), [flat_set](../flat_set/README.md),
[flat_multiset](../flat_multiset/README.md), [flat_map](../flat_map/README.md),
[flat_multimap](../flat_multimap/README.md), [priority_queue](../priority_queue/README.md) and, in concurrent,
[sorted_set](../../concurrent/sorted_set/README.md), [sorted_map](../../concurrent/sorted_map/README.md) and
[priority_queue](../../concurrent/priority_queue/README.md) — and the order `min`, `max`, `is_sorted`, the binary
searches and the sorts of [mixin::container_ops](../mixin/container_ops/README.md) use where no comparator is given;
the `<=>` of two containers orders two `char`s the same way ([mixin::comparable](../mixin/comparable/README.md)). A
program hands it to an algorithm of the standard library for the same order: `std::ranges::sort(bytes,
sgcl::less<>{})`.

## Rules

- `less<char>` compares `static_cast<unsigned char>(a) < static_cast<unsigned char>(b)`: `'\x80'` is above
  `'\x7f'` on every platform. It is `constexpr` and `noexcept`.
- `less<T>` for every other `T` is `std::less<T>` itself, a base, with its transparency where `std::less<T>` has
  one: `less<string>` and `less<string_slice>` are transparent through the library's specializations of
  `std::less` for a string and a text slice, so a `sorted_map<string, int>` is looked up by a `string_view` or a
  literal without a string made of it. `signed char` and `unsigned char` are what they are.
- `less<>` (`less<void>`) is transparent: it compares two values of any two types by `<`, and two `char`s as
  `unsigned char`. It is `constexpr`, and `noexcept` when the `<` of the two is.
- A `char` inside a `pair`, a `tuple` or a struct orders as that type's own comparison says, the standard's or
  the program's: the rule covers elements and keys that are `char`, and text.
- A program that wants the platform's order of `char` names `std::less<char>` as the `Compare` of its container.
  A `priority_queue<T>` constructed with an explicit `std::less<T>()` names its comparator type,
  `priority_queue<T, vector<T>, std::less<T>>`: the default is `sgcl::less<T>`, and a comparator of another type is
  not taken as the default.
- Its call must be noexcept, as a container's `Compare` must: `less<T>` is accepted as `std::less<T>` is, whatever
  `T`'s `<` declares.

## How it works

`less<char>` is two zero-extensions and a compare, as cheap as `std::less<char>`; `less<T>` for another `T` is
`std::less<T>`'s call; `less<>` chooses at compile time between the two.

## Template parameters

| Parameter | Description |
|---|---|
| `T` | The type of the two values compared; `void`, the default, for the transparent form that takes any two types. |

## Member types

| Type | Definition |
|---|---|
| `is_transparent` | `void`, in `less<void>`; in `less<T>` where `std::less<T>` declares it (a string, a text slice) |

## Member functions

| Function | Description |
|---|---|
| `operator()` | `true` when `a` goes before `b`: by `<`, two `char`s as `unsigned char` |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <algorithm>

using namespace sgcl;

int main() {
    // 0x80 after 0x7f, whatever the platform's char
    println("{} {}", sgcl::less<char>{}('\x7f', '\x80'), sgcl::less<>{}('\x7f', '\x80'));

    sorted_set<char> bytes = {'\x80', 'a', '\x7f'};
    for (char c : bytes) {
        print("{:x} ", uint8_t(c));
    }
    println();

    vector<char> v = {'\x80', 'a', '\x7f'};
    std::ranges::sort(v, sgcl::less<>{});  // the order of v.sort()
    for (char c : v) {
        print("{:x} ", uint8_t(c));
    }
    println();

    // transparent as std::less is: a map of strings looked up by a view
    sorted_map<string, int> ages = {{"ada", 36}, {"grace", 85}};
    string_view key = "grace";
    println("{}", ages.find(key)->second);
}
```

Output:

```text
true true
61 7f 80 
61 7f 80 
85
```

## See also

- [mixin::container_ops](../mixin/container_ops/README.md): `min`, `max`, `is_sorted`, `sort`, the binary searches,
  by this order where no comparator is given
- [mixin::comparable](../mixin/comparable/README.md): `<=>` of two containers, two `char`s by this order
- [sorted_set](../sorted_set/README.md), [flat_map](../flat_map/README.md), [priority_queue](../priority_queue/README.md):
  the containers it is the default `Compare` of
- [string: operator\<=\>](../string/operator_cmp.md): the order of text, bytes as `unsigned char`
- [core](../README.md)
