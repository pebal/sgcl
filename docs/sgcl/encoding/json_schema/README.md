[sgcl](../../README.md) › [encoding](../README.md)

# sgcl::encoding::json_schema

```cpp
#include <sgcl/encoding/json_schema.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    class json_schema;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::encoding::json_schema` is a [JSON Schema](https://json-schema.org/specification) of draft 2020-12, compiled:
its resources, anchors and references indexed, its keywords found and its patterns compiled once, then any number
of [json](../json/README.md) values validated, from any number of threads at once (it never changes). One word shared
by copying. [valid](valid.md) answers yes or no; [validate](validate.md) gives every keyword that failed with where it
failed in the value and in the schema, in the specification's "basic" output. Go's standard library has no
validator.

## Rules

- **Keywords**: every keyword of the Core and Validation vocabularies — `$id` (base URIs resolved as RFC 3986 says),
  `$anchor`, `$dynamicAnchor`, `$ref` and `$dynamicRef` (to pointers, anchors, embedded resources and the resources
  given to [compile](compile.md)), `$defs`; `allOf`, `anyOf`, `oneOf`, `not`, `if`/`then`/`else`,
  `dependentSchemas`, `prefixItems`, `items`, `contains`, `properties`, `patternProperties`,
  `additionalProperties`, `propertyNames`, `unevaluatedItems`, `unevaluatedProperties`; `type`, `enum`, `const`,
  `multipleOf`, the four bounds, `maxLength`/`minLength` (in code points), `pattern`, the counts of items,
  properties and contained items, `uniqueItems`, `required`, `dependentRequired`, `format`. Other keywords are
  annotations and ignored.
- **Values**: an integer is any number of no fraction (`1.0` is one); numbers compare and divide by their decimal
  digits when they fit 128 bits and their exponents are within 2^61 (others by their doubles), so `0.3` is a
  multiple of `0.1`; equality (`enum`, `const`, `uniqueItems`) is [json](../json/README.md)'s, numbers by value and
  objects as sets.
- **Patterns** are [txt::regex](../../txt/regex/README.md)'s, not anchored, over code points: a pattern of a
  backreference or a lookaround is refused at compile, so no schema can make a validation take exponential time.
- **Formats** are annotations, as 2020-12 says; `format_assertion` in [json_schema::options](../json_schema-options.md)
  makes `date-time`, `date`, `time`, `duration`, `email`, `hostname`, `ipv4`, `ipv6`, `uri`, `uri-reference`,
  `uuid`, `json-pointer`, `relative-json-pointer` and `regex` assert; an unknown format passes.
- **What compile refuses**: a keyword's value of the wrong type, a `$ref` no resource has, a `$ref` to a value that
  is no schema (neither an object nor a boolean), a pattern the regex does not take (`unsupported_value`), a
  `$schema` of another draft, an `$id` with a fragment. A `$ref` to an object the schema holds where no keyword
  reads a schema (under `default`, `examples`, a keyword it does not know) reads that object as a schema, its
  keywords and its own references with it: never as the empty schema every value passes. An `$id` or an anchor
  inside such a value names no resource. The URIs a compile resolves (the document's base, each `$id`'s
  resolution, each reference's part before `#`) are held to 32 bytes a byte of the schema's `$id`, `$ref` and
  `$dynamicRef` strings and of the base URIs, and 64 KiB: past it compile fails with `limit_exceeded`, its message
  naming the bound and the bytes resolved against it. A resolution is at most a base and a relative part, and a
  base is text the schema or the program gives once, so only many relative `$id`s under a long base reach it: under
  a base of 64 KiB, 32 relative `$id`s pass and the 33rd is refused, while a base of 40 bytes with 400 relative
  `$id`s, each a resource with a `$ref`, resolves 17 130 bytes against a budget of 333 120.
- **The depth**: a schema and a value of any depth are compiled and validated on a thread of any stack: a level of
  the walk is kept on the heap, not on the stack, and `max_depth` of [json_schema::options](../json_schema-options.md)
  bounds the levels of one validation (100 000 by default). A cycle of `$ref` or `$dynamicRef` that reads nothing
  (the same target met again on the same value) makes the value invalid where it closes: a `depth_limit`
  violation, reported once for a target and a value while that target is open on the value, however many
  references inside it close the cycle, and again only when a matching branch of `anyOf` or `oneOf`, a `not`, an
  `if` or a `contains` dropped that violation. A target entered k times on a value reports at most k of them.
- **The work** of one validation is bounded by its work budget, counted in steps: a step is a schema object entered
  (a `$ref` or an applicator entering a target again counting again) or a unit of a keyword's work over the value,
  each about a schema object's time ([how it works](#how-it-works) lists the charges). The budget is 16 steps a unit
  of the schema and of the value, and 65 536 (a unit is a value and a byte of each string and key, about a byte of
  their compact text; a number of several digits counts one), or `work_budget` of the options. Past it the
  validation stops: [valid](valid.md) is `false`, the last violation of [validate](validate.md) is the stop's
  (`limit_exceeded`, its message naming the steps and the bound, its keyword location the keyword whose work passed
  the budget, or the schema object's place) and nothing is collected after it. [work_budget](work_budget.md) gives
  the bound for a value.
- **The violations** [validate](validate.md) holds are `max_violations` of the options at most (100 by default),
  counting only those no applicator can drop any more: while an `anyOf`, `oneOf`, `not`, `if` or `contains` is open,
  a violation past the cap is counted, not kept, and goes with what the applicator drops. Past the cap with none
  open, the validation stops as the budget does, its last violation a `limit_exceeded` naming the violations, kept
  and counted, and the option. So validate gives no violation exactly when [valid](valid.md) is `true`, but for a
  validation the work budget stopped: validate walks a failing branch to its end where valid leaves it at its first
  failure, so it may spend more.
- **The oracle**: no validator is on the machine; the tests hold cases written from the two specifications keyword by
  keyword, in the official test suite's form.

## How it works

A compile walks the schema once and keeps, for each schema object, a node of the keywords it has and the places of their
values; an object of no keyword shares one node, and each pattern is compiled once, a `patternProperties` key's regex
kept with its node (16 bytes a key besides the regex), so a validation looks up none by its text. Each distinct URI (a
base, a resource) is kept once and the indexes (the resources, their anchors, the references' targets) name it by its
place, so what a reference costs, at compile and while validating, does not depend on the length of its base URI. The
indexes are managed maps in the schema's state, as the rest of the state is, so the collector's trigger counts a schema
let go of until it is collected, its patterns' programs too, as a [txt::regex](../../txt/regex/README.md) keeps
one. Measured, a compile allocates about 11 bytes of managed memory a byte
of the schema's JSON (2.8 KB for a resource of 260 bytes, five schema objects with a `$ref` and a `$dynamicRef`; about
61 bytes a schema object of no keyword, 258 one of a keyword), counted from its allocation to its collection: an upper
bound of what the schema keeps.

A validation walks the schema against the value, each level a frame on the heap. The walk is linear in the value for a
schema without `anyOf`, `oneOf` and the unevaluated keywords inside one another; those make every branch walk, and a
`$ref` target is walked once for each place that enters it on a value: k references to a target holding k references
walk k^2 schema objects, chains of such fan-outs multiply, and every keyword met on the way does its work over the value
again. `max_depth` bounds the levels, not such a fan-out: the work budget bounds it, charging each keyword's work where
it is done. `enum` and `const` take a step a pair of values compared and one more for every 64 bytes of strings; an
`enum` of more than 16 values is looked up through an index of its values' hashes made at compile, its value's hash and
the values of that hash compared. `uniqueItems` takes twice the array's units; `maxLength` and `minLength` a step and
one for every 64 bytes; `pattern` a step and one for every 64 bytes of the string, times 1 + the length of the run of
bytes every match of the pattern contains where that run is 2 bytes or more (the scan to where a match may begin
compares a candidate place up to the run's length; a run of one byte, found by a byte search, or none keeps a step and
one for every 64 bytes), then one for every 32 steps its regex's run takes (an instruction the run stands on, a thread
it steps at a position and, above ASCII, an item of a class asked, five under case folding), the run stopped where it
would pass the steps the budget has left; `patternProperties` a step and one for every 16 of its patterns where it is
entered (an object of no members tries none), then for each member each of its patterns asked of the name as `pattern`
is; `dependentSchemas` a step and one for every 16 of its keys where it is entered; `format` a step and one for every 8
bytes, `regex` the compiled program's units too; `type` a step a type it lists; `required` and `dependentRequired` a
step a name; `properties` a step and one for every 16 members; `additionalProperties`, `unevaluatedProperties` and
`unevaluatedItems` a step a member or item; the annotations merged a step a name or item; entering a resource a step for
every 16 of its `$dynamicAnchor` names. The value is walked once more, to count its units, only by a validation that has
spent the schema's share and the 65 536, or, under the default budget, before a pattern's run that could pass what is
left of them, so that a long string is never stopped by a budget that does not hold its share yet. A schema with a
`$dynamicRef` gives each distinct `$dynamicAnchor` name an id at compile, and a validation keeps an index by id of the
outermost resource entered that holds the name (4 bytes a distinct name, made once a validation when a resource with
names is first entered): entering and leaving a resource cost an index a name and allocate nothing, and a `$dynamicRef`
finds its resource by one lookup of its name.

Measured: a root whose `allOf` holds k `$ref`s to a target whose `allOf` holds k `$ref`s to `true` (1 + 2k + 2k^2 schema
objects) takes 80 401 steps of its budget of 161 920 at k = 200 and is valid; at k = 800 it would take 1 281 601 and
stops past its budget of 449 920. `{"items": {"enum": [0, …, 0, 1]}}` of 100 000 zeros against 150 000 ones is valid in
15 to 20 ms in Release. `twitter.json` against the benchmark's schema takes 2252 steps (11 601 against its form with
`unevaluatedProperties` at every object) of a budget of about 6.2 million. What a pattern costs follows its run, not the
size of its program: a run takes at most three times the program's work a position, and a long alternation about 800 of
its steps a two-letter code, so 50 000 country codes against an alternation of the 249 take 0.54 of the default budget
(97.6 ms in Release) and 20 000 words against an alternation of 100 take 0.18 (42 ms), neither having a run of 2 bytes
every match contains; 40 000 URLs against `^https://` take 0.011, 40 000 ISO dates 0.012, an e-mail pattern over 470 KB
of addresses 0.014. A run of 64 bytes over 1 MiB takes 1 064 962 steps, scanned in 21 to 23 ms in Release, and fan-outs
that spend the default budget on such scans stop in 0.23 to 0.37 s at runs of 3 to 64 bytes. A step costs at most about
140 ns in Release (a `$ref` entered; a keyword's step up to about 58 ns, a regex run's 32 steps about 76 ns, a scan's
step about 22 ns, up to about 42 where the text before the run's first place is scanned twice), so the default budget
holds a validation to about 2 µs a unit of the schema and the value: of the worst schemas and values of 1 MiB measured,
a fan-out of `pattern` stops at its budget in 1.26 s, fan-outs of `additionalProperties` and `unevaluatedProperties`
take 0.7 to 0.87 s, one of `patternProperties` over one member 0.47 s, one of `dependentSchemas` 0.39 s, the dynamic
scope's 0.16 s, and a fan-out of `{"$ref": ""}` stopped by `max_violations` 1.23 s; fan-outs of `patternProperties` or
`dependentSchemas` against `{}` stop at their budgets within 2 ms.

`uniqueItems` sorts the items' hashes and compares the items of one hash, O(n log n); an array holding numbers kept as
text or integers past 2^53 (which share a double by the thousand) looks each item up among the ones before it, those
numbers by their exact value, and items that are arrays or objects holding such numbers of one double are still compared
with one another. With `format_assertion`, `format` `regex` compiles each string of the value once a validation, its
verdict kept for the rest of it (about 40 bytes a string, given back when the validation returns; the regex a compile
leaves, about 0.8 KB of managed memory for a short pattern and for a longer one its instructions' block besides, 16
bytes an instruction in the collector's size class or 64 KB pages that hold them, up to twice that just past a class's
edge (66 284 bytes for 2 048 instructions), is the collector's to take back), and a property name `propertyNames` checks
the same way, once a validation for each member of the instance, however many references reach it. A message of
[validate](validate.md) shows a value by at most 80 characters (its first 77 and `...`) and writes no more of it;
[valid](valid.md) makes no message. What validate holds while it walks is bounded by `max_violations`: measured, about
524 bytes a violation kept (185 in the result, the rest working records given back when it returns), so the default 100
hold about 52 KB, and the ones counted under an open applicator cost nothing: a matching `anyOf` of 500 or of 2000
failing branches leaves validate 59 216 bytes of peak (311 632 and 1 197 136 without a cap). A schema and a value of 280
KB (an `anyOf` of 5000 failing branches under `items`, 50 000 strings) end with 101 violations and 49 840 bytes of peak.

## Member types

| Type | Definition |
|---|---|
| `error` | [encoding::error](../error/README.md) |
| `violation` | a failed keyword and where: [json_schema::violation](../json_schema-violation.md) |
| `options` | what compile and the validations do: [json_schema::options](../json_schema-options.md) |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](json_schema.md) | the schema true, or a schema written in the program |
| [compile](compile.md) | a schema of a json value, with its resources (static) |
| [of](of.md) | the schema of a program's described type (static) |
| [parse, load](parse.md) | a schema of a text, of a file (static) |
| [valid](valid.md) | whether a value is valid |
| [validate](validate.md) | every keyword a value fails |
| [id](id.md) | the root's URI |
| [work_budget](work_budget.md) | the steps a validation of a value may take |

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
    auto order = encoding::json::parse(R"({"id": "PL-17",
        "items": [{"sku": "A1", "qty": 2}, {"sku": "B2", "qty": 0}]})").value();
    println(schema.valid(order));
    for (const auto& v : schema.validate(order)) {
        println("{}: {}", v.instance_location, v.message);
    }
}
```

Output:

```text
false
/items/1/qty: 0 is less than the minimum 1
```

## See also

- [json](../json/README.md), [json::patch](../json/patch.md)
- [sgcl::encoding](../README.md)
