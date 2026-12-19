[sgcl](../README.md) › [encoding](README.md)

# sgcl::encoding::value_kind

```cpp
#include <sgcl/encoding/family.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    enum class value_kind : uint8_t {
        null,
        boolean,
        number,
        string,
        bytes,
        array,
        map,
        other
    };
}
```

`sgcl::encoding::value_kind` is the kind of a document's value in the names every tree format shares: what a
function over JSON, TOML, YAML, CBOR and a property list alike tells apart. Every member of the family
[document](family/document.md) gives it, `value_kind()` — [json](json/value_kind.md),
[toml](toml/value_kind.md), [yaml](yaml/value_kind.md), [cbor](cbor/value_kind.md),
[plist](plist/value_kind.md), and the token of a JSON reader, [json::token](json-token/value_kind.md) — and
[mixin::document_ops](mixin/document_ops/README.md) works its conversions out of it. Each format's `type()` keeps
its own kinds and their names — [json::kind](json-kind.md)'s `object`, [toml::kind](toml-kind.md)'s dates and
times, [cbor::kind](cbor-kind.md)'s tags — and this one names what they have in common. New kinds are added at the
end.

| Value | Description |
|---|---|
| `null` | no value: JSON's and YAML's `null`, CBOR's `null` |
| `boolean` | `true` or `false` |
| `number` | an integer or a floating-point number, however the format holds it |
| `string` | a string of text |
| `bytes` | a string of bytes: CBOR's, a property list's data |
| `array` | an ordered sequence of values |
| `map` | names or keys to values: a JSON object, a TOML table, a YAML mapping, a CBOR map, a dictionary |
| `other` | what no other kind names: a date, a tag, a simple value, a UID |

How each format's kinds map:

| Class | `null` | `number` | `string` | `bytes` | `array` | `map` | `other` |
|---|---|---|---|---|---|---|---|
| json | null | a number | a string | none | an array | an object | none |
| toml | none | an integer, a float | a string | none | an array | a table | the four dates and times |
| yaml | null | an integer, a float | a string | none | a sequence | a mapping | none |
| cbor | null, undefined | an integer, a float | a text string | a byte string | an array | a map | a tag, a simple value, an extension |
| plist | none | an integer, a real | a string | data | an array | a dictionary | a date, a UID |
| json::token | null | a number | a key, a string | none | none | none | a bracket |

A boolean is `boolean` in every class.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/utility.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

constexpr const char* names[] = {"null", "boolean", "number", "string", "bytes", "array", "map",
                                 "other"};

// The kinds of three members of any document
void kinds(const req::declares<encoding::family::document> auto& doc) {
    for (const string& key : {string("id"), string("tags"), string("owner")}) {
        print("{} ", names[to_underlying(doc[key].value_kind())]);
    }
    println("{}", doc.value_kind() == encoding::value_kind::map);
}

int main() {
    kinds(encoding::json::parse(R"({"id": 7, "tags": ["a"], "owner": {"name": "ala"}})").value());
    kinds(encoding::toml::parse("id = 7\ntags = ['a']\n[owner]\nname = 'ala'\n").value());
    kinds(encoding::cbor::map({{"id", "x7"}, {"tags", encoding::cbor::bytes(vector<byte>(1))}}));
}
```

Output:

```text
number array map true
number array map true
string bytes null true
```

## See also

- [json::kind](json-kind.md), [toml::kind](toml-kind.md), [yaml::kind](yaml-kind.md), [cbor::kind](cbor-kind.md),
  [plist::kind](plist-kind.md): each format's own kinds
- [family::document](family/document.md): the family that asks for it
- [mixin::document_ops](mixin/document_ops/README.md): the conversions worked out of it
- [the families of encoding](family/README.md)
- [sgcl::encoding](README.md)
