[sgcl](../README.md) › [encoding](README.md) › [json_schema](json_schema/README.md)

# sgcl::encoding::json_schema::options

```cpp
#include <sgcl/encoding/json_schema.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    class json_schema {
    public:
        struct options {
            bool format_assertion = false;
            uint32_t max_depth = 100000;
            uint64_t work_budget = 0;
            size_t max_violations = 100;
        };
    };
}
```

`sgcl::encoding::json_schema::options` is what [compile](json_schema/compile.md) does and what the validations of
the schema it makes do. A plain struct: set the fields that differ and pass it.

## Rules

- `options` is plain data and holds no pointer: it lives anywhere, and a constant of it may be global.

## Member objects

| Object | Description |
|---|---|
| `format_assertion` | `format` asserts for the formats the [rules](json_schema/README.md#rules) list, rather than being an annotation; `false` |
| `max_depth` | schemas inside one another while validating, each `$ref` counted: past it the value is invalid. A level is a frame of about 250 bytes on the heap, not on the thread's stack, in blocks that double, so a walk holds up to twice the frames it reached; an `$id` or a reference met under another base than the one it was compiled under adds a copy of the level's two URIs (the others read the compiled schema's), a `oneOf` its annotations, `properties` with `additionalProperties` or an unevaluated keyword the names it matched, and [validate](json_schema/validate.md) the level's step of each path once a violation below it is reported. 100 000 by default: up to about 50 MB at the deepest, a bound of memory, not of the stack |
| `work_budget` | the steps one validation may take, a step a schema object entered (a `$ref` or an applicator entering a target again counted again) or a unit of a keyword's work over the value ([how it works](json_schema/README.md#how-it-works) lists the charges): past it the validation stops, [valid](json_schema/valid.md) is `false` and the last violation of [validate](json_schema/validate.md) is a `limit_exceeded` naming the steps and the bound, nothing collected after it. 0 by default: 16 a unit of the schema and of the value, and 65 536 (a unit is a value and a byte of each string and key; [the work](json_schema/README.md#rules)); [work_budget](json_schema/work_budget.md) gives the number in effect for a value. `UINT64_MAX`: no bound |
| `max_violations` | stop after this many (1: the first alone; 0 acts as 1): [validate](json_schema/validate.md) keeps that many violations at most, counting only those no applicator can drop any more. Under an open `anyOf`, `oneOf`, `not`, `if` or `contains` a violation past the cap is counted, not kept, and goes with what the applicator drops; past the cap with none open the validation stops as the work budget does, its last violation a `limit_exceeded` naming the violations, kept and counted, and the option. [valid](json_schema/valid.md) is unchanged, and validate still gives no violation exactly when it is `true`, but at the work budget's stop. 100 by default; `SIZE_MAX`: no cap |

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::json_schema::options o;
    o.format_assertion = true;
    auto schema = encoding::json::parse(R"({"format": "date"})").value();
    auto strict = encoding::json_schema::compile(schema, o).value();
    auto lax = encoding::json_schema::compile(schema).value();
    auto value = encoding::json(string("2026-02-30"));
    println("{} {}", strict.valid(value), lax.valid(value));
}
```

Output:

```text
false true
```

A validation past its work budget, and one past `max_violations`:

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto schema = encoding::json::parse(R"({"items": {"anyOf": [{"type": "null"},
                                                                 {"type": "string"}]}})").value();
    auto list = encoding::json::parse(R"(["a", "b", "c", "d", "e", "f", "g", "h"])").value();
    auto bounded = encoding::json_schema::compile(schema, {.work_budget = 10}).value();
    println("{} {}", encoding::json_schema(schema).valid(list), bounded.valid(list));
    auto stopped = bounded.validate(list);
    println("{} | {}", stopped.back().instance_location, stopped.back().message);
    auto capped = encoding::json_schema::compile(schema, {.max_violations = 1}).value();
    auto numbers = encoding::json::parse("[1, 2, 3]").value();
    for (const auto& v : capped.validate(numbers)) {
        bool stop = v.code == encoding::errc::limit_exceeded;
        println("{} | {} | {}", v.instance_location, v.message, stop);
    }
}
```

Output:

```text
true false
/3 | the validation stopped: 11 steps against a work budget of 10 (options::work_budget)
/0 | an integer where the type is "null" | false
/0 | the validation stopped: 3 violations against max_violations 1 | true
```

## See also

- [compile](json_schema/compile.md)
- [sgcl::encoding::json_schema](json_schema/README.md)
