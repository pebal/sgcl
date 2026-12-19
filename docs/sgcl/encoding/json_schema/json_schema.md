[sgcl](../../README.md) › [encoding](../README.md) › [json_schema](README.md)

# sgcl::encoding::json_schema::json_schema

```cpp
json_schema() noexcept;                             // (1)
template<class J> requires std::same_as<J, json>
explicit json_schema(const J& schema);              // (2)
explicit json_schema(string_view text);             // (3)
template<size_t N>
explicit json_schema(const char (&text)[N]);        // (4)
json_schema(std::nullptr_t) = delete;               // (5)
```

1. The schema `true`: every value valid.
2. A schema written in the program as a [json](../json/README.md) value: [compile](compile.md)`(schema).value()`.
   It takes a `json` exactly: a value of another type is spelled `json(…)` at the call, so a boolean schema is
   `json_schema(json(true))` and `json_schema(true)` does not compile, and a text never becomes a JSON string here: it
   reaches (3) and is read as the schema it spells.
3. A schema written in the program as text: [parse](parse.md)`(text).value()`, the schema the text spells. The text
   is given as a [string_view](../../core/aliases.md), which every text converts to: a string or a piece of one, a
   `std::string`, a `char*` or a `const char*` up to its NUL.
4. The same of a literal or an array of `char`: its characters up to its first NUL or its end, whichever comes first,
   so an array filled to the brim has no NUL and is not read past its end. The better match for an array than (3), so
   an array never decays to a pointer read to its NUL.
5. Deleted: `json_schema(nullptr)` does not compile, nor does `json_schema(0)`, which would otherwise reach the text's
   view; neither is the schema `null`.

The copy and the move are the implicit ones and copy the handle: a moved-from schema is the same schema.

## Parameters

| Parameter | Description |
|---|---|
| `schema` | the schema, a json value |
| `text` | the schema's JSON text |

## Complexity

- (1) Constant.
- (2) Linear in the size of the schema.
- (3–4) Linear in the size of the text, as [parse](parse.md).

## Exceptions

- (1) None.
- (2) [bad_expected_access](../../core/bad_expected_access/README.md)`<encoding::error>` for a value that is no schema;
  its `error()` is the one [compile](compile.md) returns.
- (3–4) `bad_expected_access<encoding::error>` for a text that is no JSON or no schema; its `error()` is the one
  [parse](parse.md) returns.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    println(encoding::json_schema().valid(encoding::json::parse("[1, {}]").value()));
    encoding::json_schema positive(R"({"type": "number", "exclusiveMinimum": 0})");
    println("{} {}", positive.valid(encoding::json(3)), positive.valid(encoding::json(-1)));
    encoding::json_schema nothing(encoding::json(false));
    println(nothing.valid(encoding::json(3)));
    try {
        encoding::json_schema wrong(R"({"type": 7})");
    } catch (const bad_expected_access<encoding::error>& e) {
        println(e.error().message());
    }
}
```

Output:

```text
true
true false
false
type that is none of the seven, or no array of them (at /type)
```

## See also

- [compile](compile.md)
- [sgcl::encoding::json_schema](README.md)
