[sgcl](../../README.md) › [core](../README.md)

# sgcl::mapper\<T\>

```cpp
#include <sgcl/core/mapper.h>   // not in <sgcl/core.h>; also through <sgcl/encoding.h>

namespace sgcl {
    template<class T>
    class mapper : public mapper_view<T>;
}
```

**Requires [box](../box/README.md) outside a stack or a managed object.**

`sgcl::mapper<T>` is a [mapper_view](../mapper_view/README.md) that also writes: the entries a format sets when it
reads a `T` — JSON, XML, CSV, protobuf, CBOR, a form or a query of an HTTP request, the layers of settings — each a
member or a setter, a setter that may check what it is given and refuse it. A setter's refusal is the format's
`invalid_value` at the entry's path (`/email: not an e-mail address`). `mapper<T>()` is the default view of a type
with `describe`, every field written and read. A mapper is a view: a format that writes takes it as one, and a
`mapper_view` made of it shares its state.

## Rules

- **The second element of an entry writes, the third reads**: `{"id", &T::id}` is written only, `{"id", &T::id,
  &T::id}` written and read (in place, at one offset), `{"name", setter, getter}` the same through functions; a
  member and a function mix (`{"n", &T::n, getter}`, `{"n", setter, &T::n}`). An entry read only belongs to a view:
  a getter where the setter stands is a compile-time error. An entry has one type: what the setter takes is what
  the getter gives.
- **A setter** is a function of `(T&, V)` (a lambda with concrete parameters, a `void (T::*)(V)`) returning
  `void`, `bool` (`false` refuses) or `expected<void, string>` (the error refuses, with its words). Its `V` is
  made by default, filled by the format and given to it.
- **Mass assignment is refused by the shape of the entries**: a format reading through a mapper sets only what
  the mapper writes; a key of an entry read only, or of no entry, is passed over (`unknown_field` under a
  format's option that rejects unknown keys).
- **Extending a view**: `mapper(view, {...})` keeps the view's entries in their order, read only; an entry of a
  name the view has gives it a setter (and a third element a getter in place of the view's); a new name is
  appended. `T` is deduced from the view.
- **The value form**: `mapper<T>(entries, setter[, getter])` reads `T` from one value (an id, a text): a format gives
  the setter what is not an object; a setter whose `V` is [json](../../encoding/json/README.md) is given every input
  whole, its own decoder; a format that cannot give `V` (protobuf a `json`) fails with `unsupported_value` and the
  path. Named entries of a scalar are its representations: an object of exactly one of them is read through it,
  `{"in": 2}`; two are an error with the path (`one representation expected, got in, px`).
- Immutable, one word, a move a copy, threads at will: as a [mapper_view](../mapper_view/README.md).

## How it works

The state is made once by the constructor, as a [mapper_view](../mapper_view/README.md)'s: the entries with their
setters' and getters' closures, the offsets of the members found from an object made by the default constructor,
an index of the names. A format reading through a mapper finds each key by the index (or as the entry after the
last one, for input written in the mapper's order) and writes a member entry in place, at its offset, with no
call. A setter that is a function is given a `V` made by default on the stack, filled by the format, then moved
to it: one value made per entry read and no allocation of the mapper's own beyond what `V` allocates; its refusal
carries its words into the format's error. [clone](../../encoding/clone.md) through a mapper, which keeps values
across its steps, and protobuf's readers, for a value that may hold a message, make such a `V` as a managed object
and give it to the setter when it is filled.

## Template parameters

| Parameter | Description |
|---|---|
| `T` | the type written and read; a format reading one makes it by its default constructor |

## Member types

| Type | Definition |
|---|---|
| `entry` | an entry made by braces: `{name, setter}`, `{name, setter, getter}`, either with a mapper of the entry's records after them and `field_options` last; the name a text of the library or the program (a `string`'s object shared) or a view of any other text (a literal, a `std::string`), copied ([family::text](../family/text.md)) |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](mapper.md) | the default view, entries and a value form, a view extended, a narrowing |
| `operator=` | the state of another mapper, shared |

#### Entries

| Function | Description |
|---|---|
| [writable](writable.md) | whether an entry has a setter |
| [size](../mapper_view/size.md), [name](../mapper_view/name.md), [find](../mapper_view/find.md), [readable](../mapper_view/readable.md) | from `mapper_view` |

#### Values

| Function | Description |
|---|---|
| [set](set.md) | an entry set from a `V` |
| [set_text](set_text.md) | an entry set from its text |
| [make](make.md) | a `T` made by default, one entry set |
| [get](../mapper_view/get.md), [get_text](../mapper_view/get_text.md), [as_value](../mapper_view/as_value.md) | from `mapper_view` |

## Deduction guides

`mapper(view, {...})` deduces `T` from the view extended (a `mapper_view<T>` or a `mapper<T>`), and
`mapper(m, {"name", "id"})` from the mapper narrowed.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

struct account {
    string email;
    int age = 0;
};

int main() {
    auto form = mapper<account>({
        {"email",
         [](account& a, const string& v) -> expected<void, string> {
             if (!v.contains('@')) {
                 return unexpected(string("not an e-mail address"));
             }
             a.email = v;
             return {};
         },
         &account::email},
        {"age", &account::age, &account::age, {.required = true, .min = 0, .max = 150}},
    });
    auto ok = encoding::json::parse(R"({"email":"ala@example.com","age":30})", form);
    println("{} {}", ok->email, ok->age);
    auto bad = encoding::json::parse(R"({"email":"ala","age":30})", form);
    println(bad.error().message());
    auto old = encoding::json::parse(R"({"email":"a@b","age":200})", form);
    println(old.error().message());
}
```

Output:

```text
ala@example.com 30
1:10 /email: not an e-mail address
1:22 /age: more than the maximum 150
```

## See also

- [mapper_view\<T\>](../mapper_view/README.md): the entries read
- [field_options](../field_options.md): the options of an entry
- [mapper_error](../mapper_error/README.md): what `set` and `make` report
- [encoding::json::parse](../../encoding/json/parse.md), [csv::reader::read](../../encoding/csv-reader/read.md),
  [net::http::request::json](../../net/http/request/json.md): mappers given to the formats
- [sgcl::core](../README.md)
