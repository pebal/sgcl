[sgcl](../../../README.md) › [encoding](../../README.md) › [family](README.md)

# sgcl::encoding::family::document

```cpp
#include <sgcl/encoding/family.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding::family {
    struct document;  // value_kind(), as_string(), size(), t[key], t[index], contains(key), elements();
                      // implies sgcl::family::text
}
```

The family of the values of a tree format: a type whose value has a kind in the names every format shares
([value_kind](../value_kind.md)), a text whatever its kind, elements or members, and a member by its key or an
element by its position, and that declares the family in one line. Its members are [json](../json/README.md),
[toml](../toml/README.md), [yaml](../yaml/README.md), [cbor](../cbor/README.md) (and so MessagePack's values,
which are cbor's) and [plist](../plist/README.md). A function that reads settings, a configuration or a message
in whichever format it came takes the family, and the conversions every member shares — `j["port"].as_int(80)`
— come from its provider. What only some formats have — TOML's dates, CBOR's tags and byte strings, the data and
the UIDs of a property list, a JSON number's literal — is the class's own, each format's `type()` with its own
kinds.

[json::token](../json-token/README.md) derives the provider for its conversions and declares nothing: a token is a
piece of a text a reader gives, not a tree, and its text is a slice of the reader's memory. The family is static: a
function over it takes the full class and calls its operations through its own type.

## Contract

What a function over `const req::declares<encoding::family::document> auto&` may call, all of it on a `const`
object.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `value_kind()` | `value_kind() const`, exactly `encoding::value_kind` | the kind of the value in the shared names: a JSON object, a TOML table, a YAML mapping, a CBOR map and a dictionary are `map`; a format's kind no shared name covers is `other` | required | constant |
| `as_string()` | `as_string() const`, exactly `string` | the text of the value whatever its kind: a string's characters, a number's text, `true` or `false`, `""` for null, a collection's text in its format; each class's page says its form | required, the class's own | a string node: constant, its object shared; a number or a boolean: a short string made; a collection: linear in its text |
| `size()` | `size() const`, exactly `size_t` | the elements of an array or the members of a map; 0 for any other value | required | constant |
| `t[key]` | `operator[]` of a `const string&`, `const`, convertible to `T` | the member under the key; a missing one, or one asked of a value that is no map, is the format's empty value (null in json, yaml and cbor, an empty table in toml, an empty dictionary in a property list) | required | the class's lookup |
| `t[index]` | `operator[]` of a `size_t`, `const`, convertible to `T` | the element at the position, the empty value past the end or of a value that is no array | required | constant |
| `contains(key)` | `contains(const string&) const`, exactly `bool` | whether the map has a member under the key | required | the class's lookup |
| `elements()` | `elements() const`, exactly `slice<const T>` | the elements of an array, empty for any other value | required | constant |

The contract asks for no `noexcept`.

## Implications

`document` implies [sgcl::family::text](../../core/family/text.md): a document's text is its `as_string()`, so a
member passes wherever text is kept — `string s = j["host"];`, a parameter `const req::declares<family::text> auto&`
— and a number's text is converted, `string(j["port"])` is `"8080"` for the number 8080 as for the string. The
class's own form is `as_string()` alone: a number's or a collection's text is made on each call, so a member has no
`as_slice()` of its own, no `as_string_view()` and no [bytes](../../core/family/bytes.md)
(`req::declares<json, family::bytes>` is false), and a `string_slice(j)` holds the string the call made. The
members do not derive [mixin::text](../../core/mixin/text/README.md): its read side (`find`, `starts_with`, the
comparisons with every text) would give a node's `contains` and `==` another meaning. A node compares in its own
meaning with the library's texts — a `string`, a literal, a `string_slice`, a `slice<char>`, in either order: a
string node of those characters, so the number 8080 equals none of them — and has no order against them: `s < j`
does not compile, in either order ([json's operator==](../json/operator_cmp.md)). A text type of the program's own
that derives `mixin::text` is none of these: its provider's `==` and `<=>` take a node as the text its `as_string()`
gives.

## Provider

[mixin::document_ops\<D\>](../mixin/document_ops/README.md) gives, over the class's `value_kind()` and
`as_string()`, the questions and the conversions of every member: the questions of the kind `is_bool`, `is_int`,
`is_uint`, `is_double` and `is_string` (a string `"8080"` is no int), the conversions `as_bool()`, `as_int()`,
`as_uint()` and `as_double()`, each an `optional` of the value where a conversion exists (`"8080"` gives 8080,
`1.5` gives 1) and a form with a fallback, `as_x().value_or(fallback)`, and `empty()`; it gives no form of
`as_string()`, which is the class's own. Every member derives it. A string is read as a number in its format's
grammar, which the class gives the provider; a class of the program that gives none has its strings read in
JSON's. Each form costs a static call of the class's own members: a number's word read in json and cbor, its kept
text in toml and yaml ([how it works](../mixin/document_ops/README.md#how-it-works)).

## Value

None. A function keeps a document as the class it is; a copy shares the tree.

## The form of a function

- A function over any member takes the full class, `const req::declares<encoding::family::document> auto&`, and
  calls the contract's and the provider's members by name, `config["port"].as_int(80)`: the class's own methods
  run, a static call, and nothing is made at the call but what the method makes. A sink or a task takes the class
  by value.
- A test checks membership with `static_assert(req::declares<T, encoding::family::document>)`, and its negation
  for a type outside the family: [xml](../xml/README.md), [ini](../ini/README.md), `json::token`, a
  [string](../../core/string/README.md), a class of the program with the members and no line.

## A class of the program

A class joins by the line, `using families = sgcl::families<encoding::family::document>;`, and the seven members of
the contract's shape; it derives [mixin::document_ops](../mixin/document_ops/README.md) for the questions and the
conversions.

## Satisfied by

- `json`, `toml`, `yaml`, `cbor` and `plist`;
- a class with the line and the seven members.

Not by [xml](../xml/README.md), whose node has attributes, text and children rather than one kind, nor by
[json::token](../json-token/README.md), nor by a class with the same members and no line.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

// The address of a server in any tree format, with defaults
void connect(const req::declares<encoding::family::document> auto& config) {
    auto host = config["host"];
    string name = host.is_string() ? host.as_string() : string("localhost");
    println("{}:{}", name, config["port"].as_int(80));
}

int main() {
    connect(encoding::json::parse(R"({"host": "example.com", "port": 443})").value());
    connect(encoding::toml::parse("port = 8080").value());
    connect(encoding::yaml::parse("host: db\nport: '5432'\n").value());
    connect(encoding::plist::dictionary({{"port", 6379}}));

    encoding::json doc = encoding::json::parse(R"({"port": 8080})").value();
    string port = doc["port"];
    println("{} {}", port, req::declares<encoding::json, family::text>);
    println("{} {}", req::declares<encoding::cbor, encoding::family::document>,
            req::declares<encoding::json::token, encoding::family::document>);
}
```

Output:

```text
example.com:443
localhost:8080
db:5432
localhost:6379
8080 true
true false
```

## See also

- [The families of encoding](README.md)
- [mixin::document_ops](../mixin/document_ops/README.md): the provider, the conversions of every member
- [value_kind](../value_kind.md): the kinds in the names every format shares
- [sgcl::family::text](../../core/family/text.md): the family a document is a member of by implication
- [req::declares](../../core/req/declares.md)
