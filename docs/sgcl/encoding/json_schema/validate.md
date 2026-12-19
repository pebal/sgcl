[sgcl](../../README.md) › [encoding](../README.md) › [json_schema](README.md)

# sgcl::encoding::json_schema::validate

```cpp
vector<violation> validate(const json& instance) const;
```

Every keyword the value fails, in the schema's order, each a [violation](../json_schema-violation.md): where in the
value, the path through the schema (`$ref`s in it), the keyword's absolute place and a message. A failed `anyOf` or
`oneOf` of no matching branch gives its branches' violations and its own; a branch that matches leaves none. A cycle
of `$ref` that reads nothing is one violation for a target and a value while that target is open on the value,
however many references close it.

At most `max_violations` of the [options](../json_schema-options.md) are kept (100 by default), counting only those
no applicator can drop any more: under an open `anyOf`, `oneOf`, `not`, `if` or `contains` a violation past the cap
is counted, not kept, and goes with what the applicator drops. The violation past the cap with none open, or the
step past the work budget, ends the validation with a violation of its own, a `limit_exceeded` made where it
stopped, its message naming the violations or the steps and the bound, and nothing is collected after it. Empty
exactly when [valid](valid.md) is `true`, but at the work budget's stop: validate walks a failing branch to its end
where valid leaves it at its first failure, so it may spend more of the budget.

## How it works

While it runs, a level whose subschemas reported a violation keeps its place once (its steps of the paths, a few
dozen bytes), shared by every violation below it, and the strings are made at the end for the violations given:
those a matching branch of `anyOf` or `oneOf`, a `not`, an `if` or a `contains` drops cost no strings. What it keeps
is bounded by the cap: measured, a violation of a short path costs about 524 bytes while validate walks (185 of them
in the result, the rest working records given back when it returns), 100 of them, the default cap, about 52 KB; the
violations counted under an open applicator cost nothing (59 216 bytes of peak for a matching `anyOf` of 500 or of
2000 failing branches). A schema and a value of 280 KB (an `anyOf` of 5000 failing branches under `items`, 50 000
strings) end with 101 violations and 49 840 bytes of peak. With `format_assertion`, `format` `regex` compiles each
string of the value, and each property name `propertyNames` checks, once a validation, its verdict kept for the rest of
it (about 40 bytes a string or a name, given back when validate returns; each compile leaves its regex to the
collector, about 0.8 KB for a short pattern and for a longer one its instructions' block besides, 16 bytes an
instruction in the collector's size class or 64 KB pages, up to twice that just past a class's edge: 66 284 bytes for
2 048 instructions).

## Parameters

| Parameter | Description |
|---|---|
| `instance` | the value |

## Return value

The violations.

## Complexity

Linear in the value and the violations, for most schemas (see [the cost](README.md#how-it-works)), and in the length
of the violations' paths: a violation d levels deep is given with paths of d steps. At most the work budget's steps
are taken and `max_violations` violations kept.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto schema = encoding::json_schema::parse(R"({
        "$id": "https://example.com/order.json",
        "type": "object",
        "required": ["id", "items"],
        "properties": {
            "id": {"type": "string", "pattern": "^[A-Z]{2}-[0-9]+$"},
            "items": {"type": "array", "minItems": 1, "items": {"$ref": "#/$defs/item"}}
        },
        "$defs": {
            "item": {"type": "object", "required": ["sku", "qty"],
                     "properties": {"sku": {"type": "string"},
                                    "qty": {"type": "integer", "minimum": 1}}}
        }
    })").value();
    auto order = encoding::json::parse(R"({"id": "X",
        "items": [{"sku": 1, "qty": 1}, {"qty": 0}]})").value();
    for (const auto& v : schema.validate(order)) {
        println("{} | {} | {}", v.instance_location, v.keyword_location, v.message);
    }
}
```

Output:

```text
/id | /properties/id/pattern | a string the pattern "^[A-Z]{2}-[0-9]+$" does not match
/items/0/sku | /properties/items/items/$ref/properties/sku/type | an integer where the type is "string"
/items/1 | /properties/items/items/$ref/required | a required property is missing: sku
/items/1/qty | /properties/items/items/$ref/properties/qty/minimum | 0 is less than the minimum 1
```

At most `max_violations`, then the stop:

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto rules = encoding::json::parse(R"({"items": {"type": "integer"}})").value();
    auto schema = encoding::json_schema::compile(rules, {.max_violations = 2}).value();
    auto list = encoding::json::parse(R"(["a", "b", "c", "d"])").value();
    for (const auto& v : schema.validate(list)) {
        println("{} | {}", v.instance_location, v.message);
    }
}
```

Output:

```text
/0 | a string where the type is "integer"
/1 | a string where the type is "integer"
/2 | the validation stopped: 3 violations against max_violations 2
```

## See also

- [valid](valid.md)
- [work_budget](work_budget.md)
- [json_schema::violation](../json_schema-violation.md)
- [sgcl::encoding::json_schema](README.md)
