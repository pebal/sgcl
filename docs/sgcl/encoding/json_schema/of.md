[sgcl](../../README.md) › [encoding](../README.md) › [json_schema](README.md)

# sgcl::encoding::json_schema::of\<T\>

```cpp
template<class T>
static json of();                              // (1)
template<class T>
static json of(const mapper_view<T>& view);    // (2)
```

The JSON Schema (draft 2020-12) of the JSON [json::stringify](../json/stringify.md) writes of a `T`, made from `T`'s
[description](../../core/field_list/README.md), for OpenAPI documents, forms and the tool schemas of language models: a type
with `describe` an object of its fields' properties, [required](../../core/field_list-field/required.md) ones under `required`; an
integer its type's range, a float a number, a string a string, an enum of [names](../../core/field_list-field/names.md) their `enum`, a
[quoted](../../core/field_list-field/quoted.md) number or enum without names a string; a container an array (a set `uniqueItems`, a
fixed array its length), a map an object of `additionalProperties`, a pair or a tuple `prefixItems`, an optional and
a pointer `anyOf` with null, a [tagged](../../core/field_list-field/tagged.md) variant `oneOf` its alternatives with their tag; the
[constraints](../../core/field_list-field/min.md) of a field as `minimum`, `maximum`, `minLength`, `maxLength`, `minItems`,
`maxItems`, `pattern`, `enum`. A type met again inside itself (the node of a tree) is a definition under `$defs`,
referred to by `$ref`.

The value [compile](compile.md) takes, to validate JSON from outside before it is read: `json_schema::compile(json_schema::of<T>())`.

1. By `T`'s default view.
2. Of what [json::stringify](../json/stringify.md)`(value, view)` writes: the view's readable entries (a computed one
   by the type its getter gives) and their [field_options](../../core/field_options.md), every `T` under it through
   the view. `T` is deduced from the view.

## Parameters

| Parameter | Description |
|---|---|
| `view` | (2) the view whose JSON the schema is of |

## Return value

The schema, with `$schema` naming draft 2020-12.

## Complexity

Linear in the fields of the types under `T`, each type a value made of it to describe. The walk goes into `T` 64
levels at most, a level a field, an element, an optional, a pointer, an alternative or a value form: a type met again
inside itself is a `$ref` and no level more, so only a type composed of other types that deep reaches the bound. Its
deepest type takes at most about half of a thread of 128 KB in an optimized build.

## Exceptions

- `std::invalid_argument` for a type nested past 64 levels, as [avro_schema::of](../avro_schema/of.md) refuses one.
- What the description and the construction of `T` throw.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

struct node {
    string name;
    int priority = 0;
    vector<tracked_ptr<node>> children;

    void describe(field_list& f) {
        f.add("name", name).required().length(1, 20);
        f.add("priority", priority).min(0).max(9);
        f.add("children", children);
    }
};

int main() {
    println(encoding::json_schema::of<node>().to_string());
}
```

Output:

```text
{"$schema":"https://json-schema.org/draft/2020-12/schema","$ref":"#/$defs/t1","$defs":{"t1":{"type":"object","properties":{"name":{"type":"string","minLength":1,"maxLength":20},"priority":{"type":"integer","minimum":0,"maximum":9},"children":{"type":"array","items":{"anyOf":[{"$ref":"#/$defs/t1"},{"type":"null"}]}}},"required":["name"]}}}
```

## See also

- [compile](compile.md)
- [field](../../core/field_list-field/README.md): the options and constraints a schema says
- [sgcl::encoding::json_schema](README.md)
