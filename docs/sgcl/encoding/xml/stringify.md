[sgcl](../../README.md) › [encoding](../README.md) › [xml](README.md)

# sgcl::encoding::xml::stringify

```cpp
template<class T>
static expected<string, error> stringify(string_view name, const T& value,                         // (1)
                                         const style& s = compact);
template<class V, class T>
static expected<string, error> stringify(string_view name, const V& value,                         // (2)
                                         const mapper_view<T>& view, const style& s = compact);
```

The text of the element `name` made of a value of a program's type: [from](from.md), then
[to_string](to_string.md) with the style `s`. Go's `xml.Marshal(v)`, with the name of the root given here rather
than by an `XMLName` field; `stringify(name, v, xml::pretty)` is `xml.MarshalIndent`.

1. By the default views of the types.
2. Every `T` the value reaches through `view` ([mapper_view](../../core/mapper_view/README.md)), as [from](from.md)`(name,
   value, view)` makes it.

The value is written as [from](from.md) writes it, by calls for its first 32 levels and by frames below them, a view's
pair, tuple, fixed array or container as the element of its readable entries and a scalar's representations as the first
readable one that `omit_empty` does not leave out, alone (none such: its own text). A getter that changes a vector, a
deque or a fixed array under the writing gives the rest of the element from where it lies then, never a destroyed
element read, and a getter's value of a record inside such an element is copied for its writing; an element whose index
is past the container's count, or an optional's value the program's code emptied, is gone, and the writing ends in
`std::logic_error`. A list's and a set's of std's (`std::list`, `std::forward_list`, `std::set`, `std::multiset`, the
unordered ones) whose elements' writing runs the program's code (a view of the call over their type, or over a type
inside an optional, a pair, a tuple, an array or a vector of them, looked for through the first element: its getters) are
written from copies of the elements made first, by core's walk, which runs none of the program's code: that
code then sees what the container held when the writing began, and may erase from it meanwhile. Texts, numbers,
booleans and enums are given through one scratch element filled again for each element (a getter must not keep the
address of its argument past its return) (DESIGN 1564; its costs as [json::stringify](../json/stringify.md) says). A list's and a set's of the library's
(`list`, `forward_list`, `sorted_set`, `set` and the rest held by their nodes) whose elements' writing runs the program's
code are written over their nodes, each held from the start (package 1576): an element that code erases before its turn
is not written, one it adds is not written, and the container is found again where it lies after each element (one a
vector holding its record moved by its growth is written on from there); the element under way gone (erased, or its
container cleared, or destroyed where the writing finds its place again: a vector holding its record emptied, or grown
by copying the records while the container is written, its last element's code included) ends the writing in `std::logic_error` (DESIGN
1514), as [json::stringify](../json/stringify.md) answers. A getter must not destroy the value given to the call, nor erase an element of a container of the program's
own being written (its iteration is the program's code), nor assign in its place, the counts unchanged, a record whose
getter gives a value that cannot be copied by reference to memory the record owns elsewhere, as [from](from.md) says.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the name of the element |
| `value` | the value |
| `s` | the indentation and the XML declaration ([style](../xml-style.md)); `compact` by default |
| `view` | (2) the view the `T`s are written through |

## Return value

The text; otherwise the [error](../error/README.md) of [from](from.md), `errc::unsupported_value`.

## Complexity

Linear in the size of the value.

## Exceptions

What the `describe` of `T` throws, and (2) the getters and value forms of the view; `length_error` when the text
would pass `string::max_size()`; `logic_error`, "xml::stringify, xml::from: … gone", when the program's code empties or
changes what holds a value being written, as [from](from.md) says.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

#include <cmath>

using namespace sgcl;

struct book {
    string id;
    string title;
    vector<string> tags;
    optional<double> price;

    void describe(field_list& f) {
        f.add("id", id).attribute().required();
        f.add("title", title);
        f.add("tag", tags);
        f.add("price", price);
    }
};

int main() {
    book dune{"7", "Dune", {"sf", "classic"}, 45.5};
    println(encoding::xml::stringify("book", dune).value());
    dune.price = INFINITY;
    dune.tags = {};
    println(encoding::xml::stringify("book", dune, encoding::xml::pretty).value());
}
```

Output:

```text
<book id="7"><title>Dune</title><tag>sf</tag><tag>classic</tag><price>45.5</price></book>
<book id="7">
  <title>Dune</title>
  <price>INF</price>
</book>
```

## See also

- [parse](parse.md): `parse<T>`, the way back
- [save](save.md): the text into a file
- [writer::value](../xml-writer/value.md): a value written onto a stream
- [sgcl::encoding::xml](README.md)
