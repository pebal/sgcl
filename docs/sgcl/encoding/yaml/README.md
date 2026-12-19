[sgcl](../../README.md) › [encoding](../README.md)

# sgcl::encoding::yaml

```cpp
#include <sgcl/encoding/yaml.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    class yaml
    : public mixin::document_ops<yaml>
    , public mixin::file_format<yaml> {
    public:
        using families = sgcl::families<encoding::family::document, encoding::family::file_format>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::encoding::yaml` is one node of [YAML 1.2.2](https://yaml.org/spec/1.2.2/), immutable, as
[json](../json/README.md) is one JSON value: 24 bytes, a pointer, a word and a kind, shared by copying. A scalar keeps
its text as it was written and the kind the core schema reads it as — null, a boolean, an integer, a float, a string
— a sequence its elements, a mapping its members, keys of any kind. [parse](parse.md) reads one document,
[parse_all](parse_all.md) every document of a stream, and [to_string](to_string.md) writes a document in block style.
An alias is the node of its anchor, shared, not copied. A node is a [document](../family/document.md), with the
questions and the conversions of every tree format: `y["port"].as_int(80)`, a string read as a number of the core
schema (`"0x1F"` gives 31), and [as_string](as_string.md) the text of any node. Go's standard library has no YAML; what a Go program reads
with `gopkg.in/yaml.v3` into a `yaml.Node` or a `map[string]any`, this reads into a node.

## Rules

- **What is read**: every construct of YAML 1.2 — directives (`%YAML`, `%TAG`), documents (`---`, `...`, bare),
  comments, block sequences and mappings (compact, indentless, explicit `?` keys), flow collections (with single
  pairs in sequences), the five scalar styles (plain over several lines, single- and double-quoted with every escape,
  literal and folded with their chomping and indentation indicators), anchors, aliases and tags (`!local`,
  `!!core`, `!<verbatim>`, the handles of `%TAG`). Errors have their line and column.
- **The core schema** (§10.3): a plain scalar is null (`null`, `~`, nothing), a boolean (`true`, `false` in three
  cases), an integer (decimal, `0o` octal, `0x` hexadecimal), a float (with `.inf` and `.nan`), else a string; a
  quoted one is always a string. YAML 1.1's `yes`, `no`, `on`, sexagesimals and `<<` merge keys are strings and keys
  here. A core tag forces the kind (`!!str 12` is a string, `!!int "12"` an integer) and is no tag of the node; an
  application's tag (`!Ref`, `!!binary`) is kept, [tag](tag.md), and the plain text under it still read by the core
  schema.
- **What is refused**: a key given twice in one mapping, as [==](operator_cmp.md) compares keys (`0x10` and `16`,
  `+18446744073709551616` and `018446744073709551616` are one key; YAML says keys are unique; `allow_duplicate_keys`
  lets the last win), a character YAML does not allow (a control character but tab and the line breaks, a C1 control but
  NEL), invalid UTF-8, a second document where [parse](parse.md) asks for one.
- **The limits** ([yaml::options](../yaml-options.md)): collections nested deeper than `max_depth` (512), through
  aliases too; more than `max_alias_nodes` (2^20) nodes reached through aliases, a scalar's text and a tag weighing
  one node more per 64 bytes and a node one more per 32 levels of its depth (64 MiB of text at the default) — the
  billion laughs, nine anchors of nine aliases each, aliases of one long scalar or of one deep chain, stopped at once;
  a text past `max_size` (64 MiB), of a stream no more than that and a byte read.
- **What is written**: block style, two spaces a level; a string plain when it reads back as the same string, a
  literal block for text of several lines, double quotes with escapes otherwise; `[]` and `{}` for empty
  collections; a key that is a collection not empty, or one past 1000 bytes as written (quotes, escapes, tag), after
  `? `; an application's tag before its
  node; a node shared through an alias written at every place. What is read keeps its text, so `0o14` is written
  `0o14` and `~` is written `~`. Comments and styles are not kept.
- **The oracle**: libyaml reads the examples of the spec's chapter 2, the edge cases of every construct, and 600
  documents this writer wrote of random values as the same graphs (where YAML 1.1 and 1.2 differ — `?a` and `a:b` in
  flow, an anchor's characters, the uniqueness of keys — the tests name the case and the reason); the writer's text
  reads back to an equal node and writes the same text.

## Member types

| Type | Definition |
|---|---|
| `error` | [encoding::error](../error/README.md) |
| `kind` | the kind of a node: [yaml::kind](../yaml-kind.md) |
| `member` | a key and its value: [yaml::member](../yaml-member.md) |
| `options` | what a parse accepts: [yaml::options](../yaml-options.md) |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](yaml.md) | null, a boolean, an integer, a float, a string |
| [parse, async_parse](parse.md) | one document of a text or a stream (static) |
| [parse_all](parse_all.md) | every document of a text (static) |
| [to_string](to_string.md) | the node as a document |

#### Making one

| Function | Description |
|---|---|
| [sequence](sequence.md) | a sequence (static) |
| [mapping](mapping.md) | a mapping (static) |
| [tagged](tagged.md) | a node under an application's tag (static) |
| [from_json](from_json.md) | a JSON value as YAML (static) |
| [to_json](to_json.md) | the node as JSON |

#### Observers

| Function | Description |
|---|---|
| [type](type.md) | the kind |
| [is_null](is_null.md) | whether it is null |
| [is_number](is_number.md) | whether it is an integer or a float |
| [is_integer](is_integer.md) | whether it is an integer |
| [is_string](is_string.md) | whether it is a string |
| [is_sequence](is_sequence.md) | whether it is a sequence |
| [is_mapping](is_mapping.md) | whether it is a mapping |
| [value_kind](value_kind.md) | the kind in the names every tree format shares |
| [as_string](as_string.md) | the text of the node, whatever its kind |
| [text](text.md) | a scalar as written |
| [tag](tag.md) | an application's tag |

#### Element access

| Function | Description |
|---|---|
| [operator[]](operator_at.md) | an element by its index, a value by its key |
| [contains](contains.md) | whether a mapping has a key |
| [size](size.md) | the elements or members |
| [elements](elements.md) | a sequence's elements |
| [members](members.md) | a mapping's members |

#### New versions

| Function | Description |
|---|---|
| [set](set.md) | with a key set, or an element |
| [erase](erase.md) | without a key, or an element |
| [push_back](push_back.md) | with an element added |

#### Conversions

| Function | Description |
|---|---|
| [hash](hash.md) | a hash, equal for equal nodes |

#### From encoding::mixin::document_ops

The questions of the kind and the conversions, the same in every value of a tree format of the module
([mixin::document_ops](../mixin/document_ops/README.md)); a function over
[family::document](../family/document.md) takes the class.

| Function | Description |
|---|---|
| [is_bool](../mixin/document_ops/is_bool.md) | checks whether the value is a boolean |
| [is_int](../mixin/document_ops/is_int.md) | checks whether the value is a number, a whole number an `int64_t` holds |
| [is_uint](../mixin/document_ops/is_uint.md) | checks whether the value is a number, a whole number an `uint64_t` holds |
| [is_double](../mixin/document_ops/is_double.md) | checks whether the value is a number within a double's range |
| [as_bool](../mixin/document_ops/as_bool.md) | the value as a boolean where a conversion exists, or a fallback |
| [as_int](../mixin/document_ops/as_int.md) | the value as an `int64_t` where a conversion exists, or a fallback |
| [as_uint](../mixin/document_ops/as_uint.md) | the value as an `uint64_t` where a conversion exists, or a fallback |
| [as_double](../mixin/document_ops/as_double.md) | the value as a `double` where a conversion exists, or a fallback |
| [empty](../mixin/document_ops/empty.md) | checks whether the value has no elements and no members |

#### From encoding::mixin::file_format

The file's forms, the same in every format of the module kept in a file
([mixin::file_format](../mixin/file_format/README.md)); a function over
[family::file_format](../family/file_format.md) takes the class.

| Function | Description |
|---|---|
| [load, async_load](../mixin/file_format/load.md) | the value of a file, and in a task (static) |
| [save, async_save](../mixin/file_format/save.md) | the value into a file, and in a task |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | deep equality by the values read, and a string node with the characters of a string |

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::yaml config = encoding::yaml::parse(R"(
server:
  host: example.com
  port: 8080
  tls: true
paths: [/a, /b]
)").value();
    println("{}:{}", config["server"]["host"].as_string(), config["server"]["port"].as_int(80));
    for (const auto& path : config["paths"].elements()) {
        println(path.as_string());
    }
    print(config.set("debug", true).to_string());
}
```

Output:

```text
example.com:8080
/a
/b
server:
  host: example.com
  port: 8080
  tls: true
paths:
  - /a
  - /b
debug: true
```

## See also

- [json](../json/README.md): the JSON value; [to_json](to_json.md), [from_json](from_json.md)
- [cbor](../cbor/README.md)
- [family::file_format](../family/file_format.md): the family it declares
- [sgcl::encoding](../README.md)
