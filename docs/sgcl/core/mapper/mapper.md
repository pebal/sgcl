[sgcl](../../README.md) › [core](../README.md) › [mapper](README.md)

# sgcl::mapper\<T\>::mapper

```cpp
mapper() noexcept;                                                                     // (1)
mapper(std::initializer_list<entry> entries);                                          // (2)
template<class S>
mapper(std::initializer_list<entry> entries, S setter);                                // (3)
template<class S, class G>
mapper(std::initializer_list<entry> entries, S setter, G getter);                      // (4)
template<class S>
explicit mapper(S setter);                                                             // (5)
template<class S, class G>
mapper(S setter, G getter);                                                            // (6)
mapper(const mapper_view<T>& view, std::initializer_list<entry> entries);              // (7)
template<class S>
mapper(const mapper_view<T>& view, std::initializer_list<entry> entries, S setter);    // (8)
template<class S, class G>
mapper(const mapper_view<T>& view, std::initializer_list<entry> entries, S setter,     // (9)
       G getter);
mapper(const mapper& base, std::initializer_list<string> names);                       // (10)
mapper(const mapper& other) noexcept;                                                  // (11)
mapper(mapper&& other) noexcept;                                                       // (12)
```

Constructs a mapper of `T`. In an entry the second element writes and the third reads:

- `{"id", &T::id}`, `{"email", setter}`: written only;
- `{"id", &T::id, &T::id}`, `{"name", setter, getter}`, `{"n", setter, &T::n}`: written and read;
- `{"home", &T::home, &T::home, home_mapper}`: the entry's records (or what it holds of them) through a mapper of
  their own; [field_options](../field_options.md) last in any of them.

The name of an entry is kept by the mapper, so each form of an entry takes it as a function that keeps text takes
it, `const string& name`: a `string`, its object shared; a literal in braces, a `std::string`, a text slice or a
class of the program's that is a [family::text](../family/text.md) member, a string made once at the call; a
`std::string_view` only as `string(sv)`, the copy spelled at the call.

1. The type's default view, every field of `describe` written and read.
2. The entries given, in their order.
3. The entries, and the value form's setter: `T` read from one value.
4. The same with the value form's getter, the type written as that value where no entry is wanted.
5. The value form's setter alone.
6. The value form's setter and getter.
7. `view` extended: its entries kept in their order, read only; an entry of a name `view` has gives that entry
   its setter, and a third element a getter in place of the view's; a new name is appended; the options of
   `view` are kept unless the entry gives its own. `T` is deduced from `view`.
8. The same, with a value form's setter.
9. The same, with a value form's setter and getter.
10. The entries of `base` named, in the order named, their setters and getters kept.
11. The state of `other`, shared.
12. The same as (11): a mapper moved from keeps its state.

## Parameters

| Parameter | Description |
|---|---|
| `entries` | the named entries |
| `setter` | the value form's setter: a function of `(T&, V)` |
| `getter` | the value form's getter: a function of `const T&` |
| `view` | the view extended |
| `base` | the mapper narrowed |
| `names` | the names of `base`'s entries kept |
| `other` | the mapper whose state is shared |

## Complexity

- (1), (11–12) Constant.
- (2–10) Linear in the entries.

## Exceptions

- `invalid_argument` for an empty name, a name given twice, a narrowing name `base` has not, a setter of another
  type than the getter of `view`'s entry of its name (7–9), a value form whose setter and getter differ in type,
  or an extension of the default view of a type without a default constructor, or with a virtual base and not
  `final`.

The setters, the getters and their closures are kept in managed memory of the mapper's own.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

struct user {
    int64_t id = 0;
    string first_name;
    string last_name;
};

int main() {
    auto user_view = mapper_view<user>({
        {"id", &user::id},
        {"full_name", [](const user& u) { return u.first_name + " " + u.last_name; }},
    });
    auto user_mapper = mapper(user_view, {
        {"id", &user::id},
        {"full_name", [](user& u, const string& v) {
             vector<string> words(from_range, v.split(" "));
             u.first_name = words[0];
             u.last_name = words.size() > 1 ? words[1] : string();
         }},
    });
    auto u = encoding::json::parse(R"({"id":1,"full_name":"Ada Lovelace"})", user_mapper).value();
    println(u.last_name);
    println(encoding::json::stringify(u, user_mapper).value());
}
```

Output:

```text
Lovelace
{"id":1,"full_name":"Ada Lovelace"}
```

## See also

- [mapper_view](../mapper_view/mapper_view.md): the constructors of a view
- [field_options](../field_options.md): the options of an entry
- [sgcl::mapper](README.md)
