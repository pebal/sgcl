[sgcl](../../README.md) › [encoding](../README.md) › [avro_schema](README.md)

# sgcl::encoding::avro_schema::of

```cpp
template<class T>
static avro_schema of(const mapper_view<T>& v = mapper_view<T>(), string_view name = {});
```

The schema of `T`'s view: a record named `name` (`T`'s own name when empty) of the entries it reads, in order.
`bool` is a `boolean`, an integer of 32 bits or less an `int`, a wider one a `long`, an enum without
[names](../../core/field_list-field/names.md) as its underlying type (`int` for 8 and 16 bits and a signed 32-bit
type, `long` for an unsigned 32-bit type and the 64-bit ones), `float` and `double` themselves, a string a `string`, `vector<byte>` `bytes`, a [datetime](../../time/datetime/README.md) a `long` of
`timestamp-micros`, an `optional` a union of `null` and its type, a vector an `array`, a map of strings a `map`, a
described type inside a record of its own.

It is the schema of what [avro::encode](../avro/encode.md) writes through the same view: an entry's own view takes
its place over that entry's values (its `optional`s, pointers, containers and a map's values), `v` over every `T`,
and a value a view gives a value form with a getter has the type its getter gives (a number written as its text a
`string`, as an `optional`'s inner type and under an `array`'s items too). A record whose view has no named entries
is its form's type at its place, at the top too, where `name` then names nothing (the schema of a form giving a text
is `"string"`). A form with a setter alone leaves the type its own. The getters run on values made by default. A
value form counts as a level of the 64 below. Before package 1565's round 4 every enum without names was an `int`:
data written so for an unsigned 32-bit or a 64-bit enum (its values within an `int`'s range, the others refused)
reads back under the new schema, the same varint, also through the resolution of `int` to `long` with the old
schema as the writer's.

## Parameters

| Parameter | Description |
|---|---|
| `v` | the entries and their names; `T`'s own `describe` by default |
| `name` | the record's name |

## Return value

The schema.

## Complexity

O(n log n) in the entries: the schema's text is made from them and [parsed](parse.md).

## Exceptions

`std::invalid_argument` for an entry Avro has no type for (a variant, a tuple, a json), for a record no view
reaches (a type with no `describe`), and for types nested past 64 levels below the call's (a field, an element, an
`optional`, a value form each a level), which a thread of 128 KB walks.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

struct user {
    string name;
    int64_t id = 0;
    optional<string> email;

    void describe(field_list& f) {
        f.add("name", name);
        f.add("id", id);
        f.add("email", email);
    }
};

int main() {
    auto schema = encoding::avro_schema::of<user>();

    println(schema.to_string());
}
```

Output:

```text
{"type":"record","name":"user","fields":[{"name":"name","type":"string"},{"name":"id","type":"long"},{"name":"email","type":["null","string"]}]}
```

## See also

- [avro::encode](../avro/encode.md)
- [sgcl::encoding::avro_schema](README.md)
