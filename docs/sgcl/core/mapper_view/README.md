[sgcl](../../README.md) › [core](../README.md)

# sgcl::mapper_view\<T\>

```cpp
#include <sgcl/core/mapper.h>   // not in <sgcl/core.h>; also through <sgcl/encoding.h>

namespace sgcl {
    template<class T>
    class mapper_view;
}
```

**Requires [box](../box/README.md) outside a stack or a managed object.**

`sgcl::mapper_view<T>` is a view of a type: its fields as named values, read, described outside the type and as
many times as a program needs. An entry is a member (`{"id", &user::id}`), a getter that computes a value
(`{"full_name", [](const user& u) { ... }}`) or a getter of another library's type (`&point::x`), with the options
of [field_options](../field_options.md) last; one unnamed entry, the value form, says what the type is as one
value. `mapper_view<T>()` is the type's default view, the one [describe](../field_list/README.md) gives. A view
of a type is what every format takes beside the value: `json::stringify(u, public_view)` writes a `user` by the
view's entries, and every `user` the value holds — its manager, the elements of a vector — the same way.
[mapper](../mapper/README.md) is a view that also writes.

A view is what Go's struct tags are, but outside the type and more than one: several views of one type (a public
one, an internal one, an export's columns), fields computed for the output, a type of another library that has no
tags to give. `std` has nothing of the kind before C++26's reflection, which gives the members as they are and no
more.

## Rules

- **Immutable**: the entries are made in the constructor and never change after it. A copy shares the view's
  state, and a move is a copy: a view moved from keeps its entries and never turns into the default view, which
  would show what it hides. Any number of threads read through one view at once. What a getter captured (a
  scale, a pointer to a setting) may change: the view promises nothing of it.
- **One word**: a tracked pointer to the state, which holds the entries and the getters' closures; a
  [req::handle](../req/handle.md), held by [atomic](../atomic-handle/README.md) and replaced whole. The default view
  holds nothing and allocates nothing: its table is the type's, made once from `describe`.
- **The view of a call applies to every `T` it reaches**: a public view of `user` hides the password of the
  user's manager too. An entry's own view (`{"home", &user::home, home_view}`) takes its place over that entry's
  values. The tools that keep the identity of objects — [clone](../../encoding/clone.md),
  [deep_equal](../../encoding/deep_equal.md), [deep_hash](../../encoding/deep_hash.md),
  [diff_fields](../../encoding/diff_fields.md), [debug_string](../../encoding/debug_string.md),
  [validate](../../encoding/validate.md) and the CBOR of object graphs — hold an entry's view down to the first
  pointer: the object a pointer leads to is one object however it is reached, walked under the call's view alone.
- **The kinds**: a record (a class with fields) is written as an object of the view's named entries; a scalar (a
  number, a `bool`, an enum, a `string`, a type with `to_text`) is its value, and its named entries are
  alternative representations of it (a length in points, inches, pixels: read from an object of exactly one of
  them); an optional or a pointer is what it holds; a container has no value form.
- **The value form** stands for the type where one value is wanted: [get_text](get_text.md) of the object, a CSV
  field, a log's text, a record written as one value ([as_value](as_value.md): a relation by its id). In its
  absence: `to_text()`, then a conversion operator to `string` or `std::string`, then — in the places of a text —
  the type's name (`geo::point`); in the places of data (a CSV field, protobuf) a record without one is
  `unsupported_value`.
- **A view of a number, a `bool` or an enum is given at an entry**, never to a whole call, where it would turn
  every such value of the structure: the compiler says so.
- **The names are found by an index** made with the view (a table of eight entries or more); the next entry is
  looked at first, so an object written in the view's order is read without a search.

## How it works

The constructor makes the view's state once: one managed object with the entries, their names, options and
getters' closures, and an index of the names for a view of eight entries or more. The place of a member entry is
found then as its offset in the object, from an object of `T` made by its default constructor for the purpose
(a type without one, or with virtual functions or a virtual base, unless `final`, has its members reached through
their member pointers, a call per value); nothing of it is repeated per value. So a view is made once and
kept — in a [box](../box/README.md) outside a stack or a managed object — not made for each call.

A format given a view walks the view's table as it walks the default one: a member entry is read at its offset
with no call, a getter through one indirect call per value read, its value made on the stack for the time it is
written, with no allocation of the view's own. The view in force for a type is found by a short search of the
views of the call and of the entries the walk is inside, innermost first; with no view given there is no search.
The default view, `mapper_view<T>()`, holds no state: its table is the type's, made from `describe` once, the
first time a format meets the type. A tool that keeps values across its steps (the CBOR of object graphs, the
tools over object graphs, protobuf's writers for a value that may hold a message) keeps a getter's value in a managed
copy, one per entry visited.

## Template parameters

| Parameter | Description |
|---|---|
| `T` | the type viewed: a class (a record, or a type of another library), or a scalar with representations |

## Member types

| Type | Definition |
|---|---|
| `entry` | an entry made by braces: `{name, member}`, `{name, getter}`, `{name, member or getter, view}`, each with `field_options` last; the name a text of the library or the program (a `string`'s object shared) or a view of any other text (a literal, a `std::string`), copied ([family::text](../family/text.md)) |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](mapper_view.md) | the default view, a view of entries and a value form, a narrowing of another view |
| `operator=` | the state of another view, shared |

#### Entries

| Function | Description |
|---|---|
| [size](size.md) | the number of named entries |
| [name](name.md) | an entry's name |
| [find](find.md) | the index of an entry by its name |
| [readable](readable.md) | whether an entry has a getter |

#### Values

| Function | Description |
|---|---|
| [get](get.md) | an entry's value as a `V` |
| [get_text](get_text.md) | an entry's value, or the object's value form, as a text |

#### New views

| Function | Description |
|---|---|
| [as_value](as_value.md) | a view of the value form alone |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | whether two views share one state |

## Deduction guides

`mapper_view(view, {"name", "id"})` deduces `T` from the view narrowed.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

struct user {
    int64_t id = 0;
    string name;
    string password_hash;
    tracked_ptr<user> manager;

    void describe(field_list& f) {
        f.add("id", id);
        f.add("name", name);
        f.add("password_hash", password_hash);
        f.add("manager", manager);
    }
};

int main() {
    user u{7, "Ala", "$argon2id$...", nullptr};
    u.manager = make_tracked<user>(user{1, "Ola", "$argon2id$...", nullptr});
    auto public_view = mapper_view<user>({
        {"id", &user::id},
        {"name", &user::name},
        {"manager", &user::manager},
    });
    println(encoding::json::stringify(u, public_view).value());
    println(encoding::json::stringify(u).value());
}
```

Output:

```text
{"id":7,"name":"Ala","manager":{"id":1,"name":"Ola","manager":null}}
{"id":7,"name":"Ala","password_hash":"$argon2id$...","manager":{"id":1,"name":"Ola","password_hash":"$argon2id$...","manager":null}}
```

## See also

- [mapper\<T\>](../mapper/README.md): a view that writes too
- [field_list](../field_list/README.md): the default view, `describe`
- [field_options](../field_options.md): the options of an entry
- [mapper_error](../mapper_error/README.md): what `get` and `get_text` report
- [encoding::json::stringify](../../encoding/json/stringify.md), [csv::writer::write](../../encoding/csv-writer/write.md),
  [protobuf::encode](../../encoding/protobuf/encode.md), [slog::value](../../slog/value/README.md): views given to the formats
- [sgcl::core](../README.md)
