[sgcl](../../README.md) › [encoding](../README.md) › [xml_schema](README.md)

# sgcl::encoding::xml_schema::xml_schema

```cpp
xml_schema() noexcept;                         // (1)
explicit xml_schema(string_view text);         // (2)
template<size_t N>
explicit xml_schema(const char (&text)[N]);    // (3)
xml_schema(std::nullptr_t) = delete;           // (4)
```

1. The empty set: it declares nothing, so every document's root is a violation.
2. A schema written in the program, as [parse](parse.md) compiles it without a file tree. The text is given as a
   [string_view](../../core/aliases.md), which every text converts to: a string or a piece of one, a `std::string`,
   a `char*` or a `const char*` up to its NUL.
3. The same of a literal or an array of `char`: its characters up to its first NUL or its end, whichever comes first,
   so an array filled to the brim has no NUL and is not read past its end. The better match for an array than (2), so
   an array never decays to a pointer read to its NUL.
4. Deleted: `xml_schema(nullptr)` does not compile, nor does `xml_schema(0)`, which would otherwise reach the text's
   view.

The copy and the move are the implicit ones and share the set: a moved-from set keeps it.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the schema document |

## Complexity

- (1) Constant.
- (2–3) As [parse](parse.md).

## Exceptions

- (1) None.
- (2–3) [bad_expected_access](../../core/bad_expected_access/README.md)`<encoding::error>` for a text that is no
  schema, carrying the error [parse](parse.md) returns for it, its reason in `message()`.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    println(encoding::xml_schema().validate(string("<a/>")).error()[0].message);
    encoding::xml_schema note(R"(<xs:schema xmlns:xs="http://www.w3.org/2001/XMLSchema">
                                   <xs:element name="note" type="xs:string"/></xs:schema>)");
    println(note.validate(string("<note>hi</note>")).has_value());
}
```

Output:

```text
the schema set is empty: it declares no element
true
```

## See also

- [parse](parse.md)
- [sgcl::encoding::xml_schema](README.md)
