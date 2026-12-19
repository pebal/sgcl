[sgcl](../../README.md) › [core](../README.md) › [mapper_view](README.md)

# sgcl::mapper_view\<T\>::mapper_view

```cpp
mapper_view() noexcept;                                                       // (1)
mapper_view(std::initializer_list<entry> entries);                            // (2)
template<class G>
mapper_view(std::initializer_list<entry> entries, G getter);                  // (3)
template<class G>
explicit mapper_view(G getter);                                               // (4)
mapper_view(const mapper_view& base, std::initializer_list<string> names);    // (5)
mapper_view(const mapper_view& other) noexcept;                               // (6)
mapper_view(mapper_view&& other) noexcept;                                    // (7)
```

Constructs a view of `T`.

1. The type's default view: the fields `describe` gives ([field_list](../field_list/README.md)). Nothing is allocated;
   the type's table is made once, at its first use. A type with no `describe` is a compile-time error: "T has no
   default view".
2. The entries given, in their order. An entry is made by braces:
   - `{"id", &T::id}`: a data member, read in place (a member of a base of `T` too);
   - `{"name", getter}`: a function of `const T&` (a lambda with a concrete parameter, a `R (T::*)() const`) whose
     value is the entry's; its type is what the getter returns, a reference read without a copy;
   - `{"home", &T::home, home_view}`, `{"home", getter, home_view}`: the entry's values (or what they hold: an
     optional's, a pointer's, a container's elements) through a view of their own;
   - any of these with [field_options](../field_options.md) last: `{"age", &T::age, {.min = 0}}`.

   A setter in a view (`{"id", &T::id, &T::id}`, `{"n", setter}`) is a compile-time error: a view has no setters.
   The name is kept by the view, so each form takes it as a function that keeps text takes it,
   `const string& name`: a `string`, its object shared; a literal in braces, a `std::string`, a text slice or a
   class of the program's that is a [family::text](../family/text.md) member, a string made once at the call; a
   `std::string_view` only as `string(sv)`, the copy spelled at the call.
3. The entries and the value form: the view's one unnamed entry, `getter`'s value, what `T` is as one value.
4. The value form alone: a view of no named entries, `T` written as one value (a relation as its id).
5. The entries of `base` named, in the order named, with their options and their own views: a projection, as
   SQL's `SELECT` is; the value form of `base` is kept. `base` may be the default view of a type made by its
   default constructor.
6. The state of `other`, shared.
7. The same as (6): a view moved from keeps its state.

## Parameters

| Parameter | Description |
|---|---|
| `entries` | the named entries, in the order a format writes them |
| `getter` | the value form: a function of `const T&` |
| `base` | the view narrowed |
| `names` | the names of `base`'s entries kept |
| `other` | the view whose state is shared |

## Complexity

- (1), (6–7) Constant.
- (2–4) Linear in the entries (their names are copied, an index made for eight or more).
- (5) Linear in the names, and in the entries of `base`.

## Exceptions

- `invalid_argument` for an entry with an empty name, a name given twice, or a narrowing name `base` has not —
  the message says which.
- (5) `invalid_argument` when `base` is the default view of a type that has no default constructor, or a virtual
  base and is not `final`: its fields are described per object, and no place found on one object holds for all.

The getters and their closures are kept in managed memory of the view's own: what one captures, a tracked pointer
included, lives as long as the view.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

struct person {
    string first_name;
    string last_name;
    int birth_year = 0;

    void describe(field_list& f) {
        f.add("first_name", first_name);
        f.add("last_name", last_name);
        f.add("birth_year", birth_year);
    }
};

int main() {
    person p{"Ada", "Lovelace", 1815};
    auto card = mapper_view<person>({
        {"full_name", [](const person& x) { return x.first_name + " " + x.last_name; }},
        {"born", &person::birth_year},
    });
    println(encoding::json::stringify(p, card).value());

    auto by_name = mapper_view<person>([](const person& x) { return x.last_name; });
    println(by_name.get_text(p));

    auto brief = mapper_view(mapper_view<person>(), {"last_name", "birth_year"});
    println(encoding::json::stringify(p, brief).value());
}
```

Output:

```text
{"full_name":"Ada Lovelace","born":1815}
Lovelace
{"last_name":"Lovelace","birth_year":1815}
```

## See also

- [mapper](../mapper/mapper.md): the constructors of a mapper, where the second element of an entry writes
- [field_options](../field_options.md): the options of an entry
- [sgcl::mapper_view](README.md)
