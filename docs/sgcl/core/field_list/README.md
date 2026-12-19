[sgcl](../../README.md) › [core](../README.md)

# sgcl::field_list

```cpp
#include <sgcl/core/field_list.h>   // or <sgcl/core.h>

namespace sgcl {
    class field_list;
}
```

`sgcl::field_list` is the description of a type of the program by its fields, written once for every
format: a method `void describe(field_list& f)` that names each field, `f.add("name", name)`, and
sets its options on the [field](../field_list-field/README.md) that `add` returns, `f.add("age", age).omit_empty()`. What
`describe` gives is the type's default view, [mapper_view\<T\>()](../mapper_view/README.md): the one every format uses
when a call gives no view of its own. With it, the type is read and written by JSON
([json::parse\<T\>](../../encoding/json/parse.md), [json::stringify](../../encoding/json/stringify.md),
[json::as\<T\>](../../encoding/json/as.md), [json::reader::read\<T\>](../../encoding/json-reader/read.md),
[json::writer::value](../../encoding/json-writer/value.md)), by XML ([xml::parse\<T\>](../../encoding/xml/parse.md),
[xml::stringify](../../encoding/xml/stringify.md), [xml::as\<T\>](../../encoding/xml/as.md), [xml::from](../../encoding/xml/from.md),
[xml::reader](../../encoding/xml-reader/README.md)`::read<T>`, [xml::writer](../../encoding/xml-writer/README.md)`::value`: a field is a child element,
[attribute()](../field_list-field/attribute.md) an attribute, [text()](../field_list-field/text.md) the element's text), by CSV
([csv::reader::read\<T\>](../../encoding/csv-reader/read.md), [csv::writer::write](../../encoding/csv-writer/write.md): a field is a column, by
the header's name), by [protobuf](../../encoding/protobuf/README.md) (a field by its [number](../field_list-field/number.md)), by the CBOR
of object graphs and the tools over the description ([deep_equal](../../encoding/deep_equal.md) and the others), and by
[slog](../../slog/README.md), which logs it as a group of its fields.

It is what the tags of a Go structure are (`json:"name,omitempty"`), written as code: no macro, no pointer to a
member, no template on the side of the type, and the type stays an aggregate. `std` has no reflection of a
type's members to do it with. The list is filled by `describe` and read by the library; a program writes
`describe` and calls [add](add.md), and never reads a list itself. Other views of the same type — a field hidden,
a field computed, a setter that checks what it is given, a type that has no `describe` — are made outside the
type, as [mapper_view](../mapper_view/README.md) and [mapper](../mapper/README.md).

## Rules

- **One method, both ways, every format.** `describe` names the fields; reading fills them, writing reads them.
  A field may be private: the method sees it. A base class is described by calling its `describe` first,
  `base::describe(f);`.
- **A type of another library** is described by a free function `void describe(field_list& f, lib::point& p)` in
  its namespace or in `sgcl`, which argument-dependent lookup finds.
- **Two doors for a type that fields cannot describe.** `json to_json() const` with
  `static optional<T> from_json(const json&)` gives a JSON of its own (`[x, y]` for a point), and JSON alone has
  it; `string to_text() const` with `static optional<T> from_text(const string&)` gives one text for every
  format — a JSON string, a CSV field, an XML attribute or element, a key of a map (a uuid, a date). `from_json`
  or `from_text` returning `nullopt` is `type_mismatch` at the place of the value. A type with either door is
  read and written through it, its `describe` aside. What either returns is assigned into the value's place straight
  after it, with no test between them, so neither may empty, move or free what holds that place (an optional the value
  lies in, a vector's element above it, through state the program keeps): the place would be gone (DESIGN 1511).
- **A hash map and a hash set are written sorted**, by the text of the key or of the element, as Go sorts the
  keys of a map: the text of a value does not depend on the hash of its keys. [json::style](../../encoding/json-style.md)
  `::sort_keys = false` keeps their own order. A sorted or an ordered container is written in its order.
- **Reading an object**: the fields by their names, case-sensitive; a key no field has is skipped
  ([json::options](../../encoding/json-options.md)`::reject_unknown_fields`: `unknown_field`); a key given twice is
  `duplicate_key`; a field that is not there keeps its value, unless it is [required()](../field_list-field/required.md):
  `missing_field`. JSON's null in a field that is not an optional or a pointer puts the default value there, as
  Go's v2 does.
- **An integer field takes a number whose value is an integer**: `1.0` and `1e2` are 1 and 100, which Go's v2
  refuses; `1.5` is `type_mismatch`, `300` into an `uint8_t` and `-1` into an unsigned field `out_of_range`. A
  `float` field is rounded once from the decimal, never a `double` rounded again, and written with a float's
  shortest digits.
- **The errors say where**: the path of the value that failed as a JSON Pointer (`/users/3/age`), and in a text
  the line and the column ([error](../../encoding/error/README.md)). Writing, a cycle of pointers is found by the depth (512,
  `unsupported_value`), and NaN is `unsupported_value` with its path.
- **The description is made once for the type.** `describe` runs once, on an object made for it by the default
  constructor, and the place of each field becomes its offset in the object: the type's table, kept for the rest
  of the program, then serves every object, so nothing is described again per object and a name is found
  through an index rather than a walk. So `describe` adds the same fields for every object (no field under a
  condition), and only the object's own members — members of members and of base classes included; one outside
  the object ends the program with a message naming the type and the field. The names and the options are
  literals: the table keeps them. A type without a default constructor, or with virtual functions or a virtual
  base (unless it is `final`: inside a derived object a virtual base sits elsewhere), is described object by object, as it is read or written: such a type is written as any other, and read where something
  makes it first (a field of an object, an element through its own `T{}`).
- **A container of `std` holds only what holds no tracked pointer** — numbers, enums, `std::string`, `std`'s
  optionals, pairs, tuples, arrays and vectors of them — which the compiler checks: its memory is not the
  collector's. The library's containers hold anything.
- **A sequence, a set or a map is walked more than once**: the formats and the graph tools read its count, then its
  elements, each walk from its `begin()`. One whose iterator is single-pass (an input iterator and not a forward one:
  a stream's, every copy sharing one position; a [range](../range/README.md) over such an iterator) would give its
  elements to the first walk alone, so it is a compile-time error naming the type: copy it into a container (a
  `vector`, a `set`, a `map`) first.
- **What an iterator of the program's own refers to.** The graph tools ([deep_equal](../../encoding/deep_equal.md) and
  the others) keep places of elements while they walk on. So where the iterator of a container the program writes itself
  gives a reference, the element lies in one of two places: in the container, where it stays as long as the container is
  not changed (equal elements may share one place: a table of values with an index an element), or in the iterator, gone
  with its step; and all the elements of one container lie in the same of the two. It is what the standard asks of a
  forward iterator's references, and the second kind besides. The tools tell the two apart by the first elements of two
  iterations under way at once. A container that fills one place of its own again as it is iterated (an element decoded
  into the container at each step) gives neither, and the tools then read one element where another was: no test finds
  it. Such a container gives its elements by value, or keeps that place in its iterator. One read by index (its iterator
  a random-access one) has its elements in the container.

### The types a field may have

| Type | In JSON |
|---|---|
| `bool` | `true`, `false` |
| an integer type, but the characters (a `char` field is a compile-time error) | a number, range-checked when read |
| `float`, `double` | a number, with the type's own shortest digits |
| [string](../string/README.md), `std::string` | a string |
| [json](../../encoding/json/README.md) | the value as it is, Go's `RawMessage` |
| `optional<T>` | null or the value |
| `tracked_ptr<T>` | null, or a new object when read |
| `vector`, `deque`, `list`, `dynamic_array`, `immutable::vector`, `immutable::list`, any range with `push_back`; `std::vector`, `std::deque`, `std::list` | an array |
| `array<T, N>`, `std::array<T, N>`, `T[N]` | an array of exactly N |
| `set`, `sorted_set`, `ordered_set`, `immutable::set` | an array |
| `map`, `sorted_map`, `ordered_map`, `immutable::map`, keyed by a string, an integer, a `bool` or a type with `to_text` | an object, the key's text its name (a `bool`'s `true` or `false`) |
| `pair`, `tuple` | an array of their elements |
| `variant` with [tagged](../field_list-field/tagged.md) | an object with a tag; without `tagged`, `unsupported_value` |
| an enum | its integer, or one of its [names](../field_list-field/names.md) |
| a type with `describe` | an object of its fields |
| a type with `to_json` and `from_json` | its own JSON |
| a type with `to_text` and `from_text` | a string |
| a class of none of these (a type of another library) | an object of the entries of the view a call gives ([mapper_view](../mapper_view/README.md)); with none, `unsupported_value` and the path |

A type that is none of these and no class is a compile-time error.

### From code written for Go

| With Go | With sgcl |
|---|---|
| a struct with tags, `json:"name"` | `void describe(field_list& f) { f.add("name", name); }`: one method for every format and both ways |
| `json.Marshal` and `json.Unmarshal` of a struct | `json::stringify`, `json::parse<T>`, the fields by `describe` |
| `json:",omitempty"`, `json:",string"`, `xml:",attr"`, `xml:",chardata"`; v2 has no required | the options of a [field](../field_list-field/README.md): `omit_empty()`, `quoted()`, `attribute()`, `text()`, `required()` |
| `Marshaler`, `Unmarshaler` | `to_json()`, `from_json(const json&)` |
| `TextMarshaler`, `TextUnmarshaler` | `to_text()`, `from_text(const string&)`: a JSON string, a CSV field, an XML attribute, a map's key |
| interfaces and `any` in a struct | a `variant` with `.tagged("type", {...})`; a field of type `json` |
| `UnmarshalTypeError.Field` | `error.path()`: a JSON Pointer, and the line and the column |
| `encoding/gob`, `binary.Read` and `binary.Write` of a struct | [cbor::encode](../../encoding/cbor/encode.md), [cbor::decode](../../encoding/cbor/decode.md): the object graph in CBOR, a shared object once, cycles kept; [protobuf](../../encoding/protobuf/README.md) by the fields' numbers |

## How it works

The first time a format meets a described type, it makes the type's table: `describe` runs once on an object made
by the default constructor, and each field's place becomes its offset in the object, with its name, its options
and the operations of its type. The table lives for the rest of the program, one per type (per image, in a build
with a shared library); every later read or write of any object of the type walks it with no call of `describe`,
no list filled and nothing allocated for the description. A type without a default constructor, or with virtual
functions or a virtual base (unless it is `final`), is described object by object: `describe` runs on each object as it is read or written, into a list of
the walk's own (about 2 KB, one per level of nesting it is inside), which costs the call and the list each time.

## Member types

| Type | Definition |
|---|---|
| [field](../field_list-field/README.md) | the options of one field, as [add](add.md) returns them |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](field_list.md) | constructs an empty list |
| `(destructor)` | destroys the list |

#### Modifiers

| Function | Description |
|---|---|
| [add](add.md) | adds a field: its name and the member |

#### For a format

| Function | Description |
|---|---|
| [keep_unknown](keep_unknown.md) | where protobuf keeps the fields the type does not know, to write them back |

#### Capacity

| Function | Description |
|---|---|
| [size](size.md) | the number of fields |

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

enum class role { reader, writer, admin };

struct address {
    string city;
    string street;

    void describe(field_list& f) {
        f.add("city", city);
        f.add("street", street);
    }
};

struct user {
    string name;
    int age = 0;
    vector<string> tags;
    optional<address> home;
    tracked_ptr<user> manager;
    role access = role::reader;
    map<string, int> scores;

    void describe(field_list& f) {
        f.add("name", name).required();
        f.add("age", age).omit_empty();
        f.add("tags", tags);
        f.add("home", home);
        f.add("manager", manager);
        f.add("access", access).names({"reader", "writer", "admin"});
        f.add("scores", scores).omit_empty();
    }
};

int main() {
    auto u = encoding::json::parse<user>(R"({"name": "Ala", "age": 30, "tags": ["a"], "access": "admin",
        "manager": {"name": "Ola", "home": {"city": "Kraków", "street": "Długa"}}})");
    println("{} reports to {} in {}", u->name, u->manager->name, u->manager->home->city);

    u->scores = {{"go", 3}, {"cpp", 5}};
    println(encoding::json::stringify(*u).value());

    auto wrong = encoding::json::parse<user>(R"({"name": "Ala", "manager": {"name": "Ola", "age": "old"}})");
    println(wrong.error().message());
    auto missing = encoding::json::parse<user>(R"({"age": 3})");
    println(missing.error().message());
}
```

Output:

```text
Ala reports to Ola in Kraków
{"name":"Ala","age":30,"tags":["a"],"home":null,"manager":{"name":"Ola","tags":[],"home":{"city":"Kraków","street":"Długa"},"manager":null,"access":"reader"},"access":"admin","scores":{"cpp":5,"go":3}}
1:51 /manager/age: expected an integer, found a string
1:10 /name: missing field
```

## See also

- [field](../field_list-field/README.md): the options of a field
- [json](../../encoding/json/README.md): [parse\<T\>](../../encoding/json/parse.md), [stringify](../../encoding/json/stringify.md), [as\<T\>](../../encoding/json/as.md)
- [json::reader](../../encoding/json-reader/README.md), [json::writer](../../encoding/json-writer/README.md): a record at a time
- [xml](../../encoding/xml/README.md), [csv::reader](../../encoding/csv-reader/README.md), [csv::writer](../../encoding/csv-writer/README.md): the other formats
- [error](../../encoding/error/README.md): the path of what failed
- [mapper_view](../mapper_view/README.md), [mapper](../mapper/README.md): other views of a type, outside it
- [sgcl::core](../README.md)
