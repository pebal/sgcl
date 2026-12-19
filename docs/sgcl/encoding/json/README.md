[sgcl](../../README.md) › [encoding](../README.md)

# sgcl::encoding::json

```cpp
#include <sgcl/encoding/json.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    class json
    : public mixin::document_ops<json>
    , public mixin::file_format<json> {
    public:
        using families = sgcl::families<encoding::family::document, encoding::family::file_format>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::encoding::json` is one JSON value ([RFC 8259](https://www.rfc-editor.org/rfc/rfc8259)): null, a boolean,
a number, a string, an array or an object. It is immutable, as a [string](../../core/string/README.md) is: a copy is a copy
of the handle, a value is shared between threads with no lock, and a change — [set](set.md),
[erase](erase.md), [push_back](push_back.md), [set_path](set_path.md) — returns a new value and
leaves the old one as it was. A value is read with methods, `doc["server"]["port"].as_int(80)`, and a lookup
that finds nothing gives null, so a chain of lookups never fails half-way. A json is a
[document](../family/document.md), and so [text](../../core/family/text.md) too: its
[as_string](as_string.md) is the text of any value, a number's or an array's as well as a string's. An array or an object made in a loop is made
with a [builder](../json-builder/README.md), without a copy per step.

It is what Go's `any` from `json.Unmarshal` is, and nlohmann's `json` without the writes through `operator[]`;
`std` has no JSON. Where Go's `any` makes every number a `float64`, an integer here keeps its value exactly.

The same class reads and writes the program's own types: [parse](parse.md)`<T>`,
[stringify](stringify.md), [from](from.md) and [as](as.md)`<T>` take a type described by its fields
([field_list](../../core/field_list/README.md)) or any kind a field may have, and a file is one call each way,
[load](load.md) and [save](save.md). A text too large to hold whole, or a stream of values, is read a
piece at a time by a [reader](../json-reader/README.md) and written by a [writer](../json-writer/README.md). What fails in the input is
an [error](../error/README.md) with the place it failed at, never an exception.

## Rules

- **A json is 24 bytes:** a tracked pointer to what does not fit in a word, a word for a boolean or a number, and the
  kind. A string is its [string](../../core/string/README.md)'s object; an array is its elements side by side in one
  managed buffer, an object its members side by side, so [elements](elements.md) and [members](members.md) are slices of
  the buffer and walk it in order. A number costs nothing past the 24 bytes. The tree of a text in memory takes about
  the text's size to three times it: numbers in short arrays cost the most (a buffer each), objects of repeated keys the
  least (the keys shared).
- **Numbers keep their value.** An integer literal is an `int64_t` when one holds it, else an `uint64_t`, else it
  is kept as its text — `123456789012345678901234567890` is never rounded, where Go's `any` makes it a
  `float64`. Any other number is a `double`, rounded once from the decimal (`1e400` is `out_of_range`, `1e-400`
  is 0); with [options](../json-options.md)`::keep_number_text` it is kept as its literal, for amounts that cannot
  pass through a double, and [number_text](number_text.md) gives the digits. `-0` is the double −0.
- **A number is written as JavaScript and Go write it:** the shortest digits that read back as the same double,
  fixed from 1e-6 to 1e21 and with an exponent outside (`1e+21`, `1e-7`), no `.0` on an integer, −0 as `-0`. A
  double of an integer below 1e21 is written in digits without an exponent (`1e20` is `100000000000000000000`)
  and read back as an integer equal to it.
- **A question asks of the kind, a conversion converts**
  ([mixin::document_ops](../mixin/document_ops/README.md), the table of the kinds): `is_int()` is `true` of a
  number whose value is a whole number an `int64_t` holds, `2.0` and `1e2` among them, and `false` of `2.5` and of
  the string `"8080"`; `as_int()` is an `optional`, the value where a conversion exists — 2 of `2.5`, 8080 of
  `"8080"`, 1 of `true` — and `nullopt` where none does, of 2^63, `"abc"`, null and a member that is not there;
  `as_int(80)` is `as_int().value_or(80)`. A string is read as a number in JSON's grammar (RFC 8259): `"0x1F"`
  and `" 8080"` are none. Go's `encoding/json` refuses `2.0` and `1e2` for an `int64`; here they are whole
  numbers, since JSON's grammar does not tell `2.0` from `2`.
- **Equal by value** ([operator==](operator_cmp.md)). Two integers compare exactly; an integer and a double
  compare as doubles (`1 == 1.0`, and an integer past 2^53 equals the double it rounds to — what a double is
  written as, read back, equals it); two numbers kept as text compare by their digits. Objects compare as sets of
  members, in any order, as JSON means them; arrays in order. Equal values [hash](hash.md) alike.
- **An object keeps the order of its input,** members side by side; past 16 members it has a hash index too, a table of
  `uint32_t` indexes keyed by the hash of `sgcl::string`, which a text from outside cannot aim at: a managed buffer of
  numbers beside the members, a power of two 2 to 4 times their count at 4 bytes a slot (8 to 16 bytes a member), which
  the marking never reads, counted by the collector's trigger and gone with the object's collection. A key given twice
  is an error when parsing (`options::allow_duplicate_keys`: the last one wins); [object](object.md) and the
  [builder](../json-builder/README.md) keep the last one.
- **The text is always there:** [to_string](to_string.md) cannot fail on the value. A string's invalid UTF-8
  is written as U+FFFD, and a json never holds NaN or an infinity (made from one, it is an assertion in a debug
  build and null in a release one, as `JSON.stringify` writes them).
- **Deep values cost no stack.** Parsing, writing, comparing and hashing walk the tree with a stack of their own:
  `options::max_depth` (512) bounds what a parse takes, and a value built by hand may be deeper.
- **JSON Pointer** ([RFC 6901](https://www.rfc-editor.org/rfc/rfc6901)) names a value inside another:
  [at_path](at_path.md) reads it, [set_path](set_path.md) makes the value with it replaced or added,
  [erase_path](erase_path.md) without it, [path_of](path_of.md) makes a pointer of keys.
- **JSONPath** ([RFC 9535](https://www.rfc-editor.org/rfc/rfc9535)) selects many: [query](query.md) runs a query
  once, [json_path](../json_path/README.md) compiles one to run over many values.
- **JSON Patch** ([RFC 6902](https://www.rfc-editor.org/rfc/rfc6902)) and **JSON Merge Patch**
  ([RFC 7396](https://www.rfc-editor.org/rfc/rfc7396)): [patch](patch.md) applies a list of operations all or
  nothing, [merge_patch](merge_patch.md) merges an object into the value, [diff](diff.md) makes the patch from one
  value to another.
- **The keys of one parse are made once:** a thousand objects with the same fields share each key's string. The
  parser keeps, per thread and between calls, its stacks and a table of up to 256 keys of at most 32 bytes each,
  so that a key met in one document is shared with the next; a longer key is never kept.
- **A program's types go through their fields:** an error of [parse](parse.md)`<T>` or [as](as.md)`<T>`
  carries the path of the value that failed (`3:14 /manager/age: expected an integer, found a string`), and
  [stringify](stringify.md) fails where a value has no text: NaN, an enum's value past its names, nesting
  past 512 (a cycle of pointers). Their walks go by calls for 32 levels and by a stack of their own below, a
  mapper's setters, getters, constraints, views and value forms steps of it, so 512 levels fit on a thread of 128
  KB; a set's, a list's and a map's elements of the library's whose writing runs the program's code are written over
  their held nodes, by calls, and other sets' and maps' inside the container's own iteration, as
  [stringify](stringify.md#how-it-works) says, and a vector's, a deque's or a list's values are read inside the
  container's own reading, by calls, as [parse](parse.md#complexity) says. A setter must not change the count of a
  container being read; where one does, the result depends on the depth, as [parse](parse.md#return-value) says.
- **What waits:** `parse` of a stream reads it on the thread that calls it, `co_await async_parse(in)` in a task;
  the whole stream is one value. `load` and `save` work on the calling thread, their `async_` forms on the
  [blocking pool](../../async/spawn_blocking.md).

### From code written for Go

| With Go | With sgcl::encoding |
|---|---|
| `json.Unmarshal(b, &v)` with `v any` | `json::parse(text)`: immutable; integers exact where Go makes them `float64`; the defaults are v2's |
| `json.Unmarshal(b, &s)` into a struct | `json::parse<T>(text)`, `v.as<T>()`: the fields by `describe` ([field_list](../../core/field_list/README.md)); an integer field takes `1.0` and `1e2`, which v2 refuses |
| struct tags, `json.Marshal(s)` of a struct | `describe(field_list&)` and `json::stringify(s)`: one description for every format; the text Go writes, the fields in order, the keys of a map sorted |
| `json.Marshal(v)`, `json.MarshalIndent(v, "", "  ")` | `v.to_string()`, `v.to_string(json::pretty)`: the same text |
| `json.Number`, `UseNumber` | `options::keep_number_text`, `number_text()`; integers are never rounded anyway |
| `map[string]any` lookups, type switches | `doc["a"]`, `as_int()` (an `optional`), `as_int(0)`, `type()`: null for what is not there |
| `json.Unmarshal` of `2.0` or `1e2` into an `int64`: an error | `is_int()` is `true`, `as_int()` 2 and 100: JSON's grammar does not tell `2.0` from `2` |
| v2 `AllowDuplicateNames`, `AllowInvalidUTF8` | `options::allow_duplicate_keys`, `allow_invalid_utf8`; the defaults are v2's |
| `SetEscapeHTML` | `style::escape_html`, off by default, as in v2 |
| x/exp `jsonpointer` | `at_path`, `set_path`, `erase_path`, `path_of`: RFC 6901 |
| none (Go has no JSONPath) | `query("$.store.book[?@.price < 10].title")`, [json_path](../json_path/README.md): RFC 9535 |
| `evanphx/json-patch`'s `Apply`, `MergePatch` | `patch` (RFC 6902), `merge_patch` (RFC 7396), `diff` |
| `json.Valid` | `json::reader(text).skip()` and no `more()` after it ([reader](../json-reader/README.md)) |

## Member types

| Type | Definition |
|---|---|
| `error` | [encoding::error](../error/README.md) |
| [kind](../json-kind.md) | the kind of a value, an enumeration: `null`, `boolean`, `number`, `string`, `array`, `object` |
| [member](../json-member.md) | a member of an object: its key and its value |
| [options](../json-options.md) | what a parse and a reader accept |
| [style](../json-style.md) | how a value is written |
| [builder](../json-builder/README.md) | an array or an object made in a loop |
| [reader](../json-reader/README.md) | JSON read a piece at a time, from a text or a stream; a handle, a copy the same reader |
| [writer](../json-writer/README.md) | JSON written a piece at a time into a stream; a handle, a copy the same writer |
| [token](../json-token/README.md) | a piece of JSON the reader gives |

## Member objects

| Object | Description |
|---|---|
| `compact` | `static const style`: no space at all, the default of [to_string](to_string.md) and [stringify](stringify.md) |
| `pretty` | `static const style`: an indent of 2 |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](json.md) | null, a boolean, a number or a string |
| `(destructor)` | drops the handle; what it held is left to the collector |

#### Making a value

| Function | Description |
|---|---|
| [array](array.md) | an array of values (static) |
| [object](object.md) | an object of members (static) |
| [from](from.md) | the value of a program's type (static) |
| [diff](diff.md) | the JSON Patch from one value to another (static) |

#### Reading and writing

| Function | Description |
|---|---|
| [parse, async_parse](parse.md) | the value of a text or a stream, or a program's type of it (static) |
| [to_string](to_string.md) | the text of the value |
| [stringify](stringify.md) | the text of a program's value (static) |
| [as](as.md) | the value as a program's type |
| [load, async_load](load.md) | a program's type of a file (static) |
| [save, async_save](save.md) | a program's value, or this value, into a file |

#### Kind

| Function | Description |
|---|---|
| [type](type.md) | the kind of the value |
| [value_kind](value_kind.md) | the kind in the names every tree format shares |
| [is_null](is_null.md) | checks whether the value is null |
| [is_number](is_number.md) | checks whether the value is a number |
| [is_integer](is_integer.md) | checks whether the value is a number an `int64_t` or an `uint64_t` holds exactly |
| [is_string](is_string.md) | checks whether the value is a string |
| [is_array](is_array.md) | checks whether the value is an array |
| [is_object](is_object.md) | checks whether the value is an object |

#### Value

| Function | Description |
|---|---|
| [as_string](as_string.md) | the text of the value, whatever its kind |
| [number_text](number_text.md) | the literal of a number kept as text |

#### Element access

| Function | Description |
|---|---|
| [operator[]](operator_at.md) | a member by its key, an element by its index; null when there is none |
| [at_path](at_path.md) | the value at a JSON Pointer |
| [query](query.md) | the values a JSONPath query (RFC 9535) selects |
| [path_of](path_of.md) | the JSON Pointer of keys, escaped (static) |
| [elements](elements.md) | the elements of an array, as a slice |
| [members](members.md) | the members of an object, as a slice |

#### Lookup

| Function | Description |
|---|---|
| [contains](contains.md) | checks whether an object has a member under a key |

#### Capacity

| Function | Description |
|---|---|
| [size](size.md) | the number of elements or members |

#### New versions

| Function | Description |
|---|---|
| [set](set.md) | the value with a member or an element set |
| [erase](erase.md) | the object without a member |
| [push_back](push_back.md) | the array with an element appended |
| [set_path](set_path.md) | the value with the one at a JSON Pointer replaced or added |
| [erase_path](erase_path.md) | the value without the one at a JSON Pointer |
| [patch](patch.md) | the value with a JSON Patch applied, all or nothing |
| [merge_patch](merge_patch.md) | the value with a JSON Merge Patch applied |

#### Hashing

| Function | Description |
|---|---|
| [hash](hash.md) | the hash of the value, alike for equal values |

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
| [load, async_load](../mixin/file_format/load.md) | the value of a file as a tree, and in a task (static) |
| [async_save](../mixin/file_format/save.md) | the value into a file in a task, over `save(path)` |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | compares two values by value, and a value with the characters of a string |

## Complexity

- A lookup by key: linear in the number of members up to 16, constant on average past them (the hash index).
- A lookup by index, the kind and the value of a scalar: constant.
- A new version: linear in the size of the array or the object it changes, which it copies; `set_path` that for
  every container on the path. The elements themselves are handles, copied without their contents.
- Parsing, writing, comparing and hashing: linear in the size of the text or of the tree.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::json doc = encoding::json::parse(
        R"({"user": {"name": "Ala", "tags": ["a","b"]}, "count": 3, "id": 123456789012345678901})");

    string name = doc["user"]["name"].as_string();
    int64_t count = doc["count"].as_int(0);
    println("{} {}", name, count);
    for (auto& tag : doc["user"]["tags"].elements()) {
        println(tag.as_string());
    }
    for (auto& [key, value] : doc.members()) {
        println("{} is {}", key, value.to_string());
    }
    println(doc["missing"]["deeper"].to_string());

    // a new version; doc is as it was
    auto renamed = doc.set_path("/user/name", "Ola").set_path("/user/tags/-", "c");
    println(renamed["user"].to_string(encoding::json::pretty));

    encoding::json::builder squares;
    for (int i : range(5)) {
        squares.push_back(i * i);
    }
    auto report = encoding::json::object(
        {{"count", 5}, {"squares", squares.build()}, {"ratio", 0.1}});
    println(report.to_string());

    auto bad = encoding::json::parse("{\"a\": [1, 2,]}");
    println(bad.error().message());
}
```

Output:

```text
Ala 3
a
b
user is {"name":"Ala","tags":["a","b"]}
count is 3
id is 123456789012345678901
null
{
  "name": "Ola",
  "tags": [
    "a",
    "b",
    "c"
  ]
}
{"count":5,"squares":[0,1,4,9,16],"ratio":0.1}
1:13: invalid character ']' where a value was expected
```

## See also

- [field_list](../../core/field_list/README.md): the program's types, described by their fields
- [reader](../json-reader/README.md), [writer](../json-writer/README.md): JSON a piece at a time
- [error](../error/README.md): why a text is not JSON, and where
- [string](../../core/string/README.md): the other immutable value of the library
- [family::file_format](../family/file_format.md): the family it declares
- [sgcl::encoding](../README.md)
