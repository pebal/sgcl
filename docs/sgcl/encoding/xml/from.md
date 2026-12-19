[sgcl](../../README.md) › [encoding](../README.md) › [xml](README.md)

# sgcl::encoding::xml::from

```cpp
template<class T> static expected<xml, error> from(string_view name, const T& value);              // (1)
template<class V, class T>
static expected<xml, error> from(string_view name, const V& value, const mapper_view<T>& view);    // (2)
```

The element `name` made of a value of a program's type, described by `describe(field_list&)` and mapped as
[A program's types](README.md#a-programs-types) says: its fields as child elements, attributes and text, in the
order `describe` names them. A value that is text (a number, a string, an enum) is `<name>text</name>`. The tree
may be changed further, put into another, or written by [to_string](to_string.md).

1. By the default views of the types.
2. Every `T` the value reaches through `view` ([mapper_view](../../core/mapper_view/README.md)): its readable entries,
   attributes and text as their options say; a `T` whose view has no named entries is its value form. A pair, a
   tuple, a fixed array and a container are written as the element of the view's readable entries as a record is;
   one whose view has no readable entry (a [mapper](../../core/mapper/README.md)'s entries that only set) is written
   as its kind writes it, which for a pair or a tuple is no form and for a list no element of its own (below). A
   scalar's named entries are its representations: the scalar is written as the element of the first readable one
   alone, in the order of the view's entries, the others not written; an entry with `omit_empty` whose value is
   empty is left out of that choice, and the next readable one is written. Where none is readable, or `omit_empty`
   leaves out every readable one, the scalar is written as its own text.
   [as](as.md) through a mapper of the same entries reads each of them back. A list that is a record's field is its
   field's element repeated, written without its type's view.

What has no form in XML is `errc::unsupported_value` with the path of the value: a map, a tuple, a variant, a list
of lists, a `json` value; a list where the element is asked for (the root, an optional's value), which has no
element of its own: a list is a field's element repeated; a name that is not the name of an element (`name` may be
`{namespace}local`, the element `local` declaring its namespace); an attribute field `xmlns` that would put an
element `{namespace}local` in another namespace; an empty optional or a null pointer, which has no element; nesting
deeper than 512 elements. The error has no place in a text: its `message()` is the path and the words.

## How it works

The first 32 levels of the value are written by calls on the thread's stack, the deeper ones on a stack of frames of
the writing's own in memory: records, vectors and deques (an element found by its index when it is written), fixed
arrays, optionals, pointers, and a view's getters and value forms. The 512 elements of the nesting, not the thread's
stack, bound such a nesting: a level holds the builder of its element, its frame and the object its pointer leads to
until its element is made, then gives them back; a level of a record and a pointer to the next takes about 0.6 KB, the
elements and the text it writes included. The elements of every other container — a `list`, a `forward_list`, a
`dynamic_array`, an immutable sequence, a sorted, hashed or concurrent set — are written inside the container's own
iteration, by calls, and so is what lies below them, and the value of a getter or a value form that cannot be copied
inside its call: each such level below the first 32 asks for the stack left, about 1 KB a record and its list in
an optimized build, and nesting too deep for the thread's stack there is `errc::unsupported_value`.

An object a pointer leads to, and a getter's or a value form's value (copied for its frame), is held until it is
written: a getter that lets go of the program's last pointer to an object still being written does not free it under the
writing. An element of a vector, a deque or a fixed array, and every record by value inside it, is not kept by its place
across the program's code: after the program's code ran (a getter, a value form, the `empty()` of a type of the
program's asked for `omit_empty()`, a `to_text`, the `describe` of a type described object by object), the writing finds
it again from the container and its index before it reads on, and a record of plain members, which runs none, pays
nothing for it. A getter's or a value form's value of such a record is copied for its writing, by calls as by frames (an
allocation a value), so that a reference it returns into the record is not read after the record moved; a number, a
boolean, a string or an enum, or an optional, a fixed array, a vector or a deque of them, is read whole before any more
of the program's code runs, with no copy; a value that cannot be copied is read where the getter gave it while the
record keeps its place and every vector and deque around it its count, and is gone once the program's code moved the
record or changed such a count (an erase or an insert, before the record or after it): the writing ends in
`std::logic_error`, nothing read from where the value lay. A getter that gives such a value by reference to memory the
record owns elsewhere (through a pointer or a container of its own) must not run beside code that replaces the record
where it lies and leaves the counts as they were (an assignment of the element, or an erase and an insert in one run of
the program's code): the writing cannot tell that from a record left where it was without a record's size, which the
library's description of a type does not give. A getter that changes the container under the writing so gives the rest
of the element from where it lies then: after a growth the same element, after an erase or an insert before it what the
container holds at that index, and the container's elements end at its count; an element whose index is past the count
is gone, and so is the value of an optional the program's code emptied while the value is written (an optional's value
is found again from the optional after such code, inside such an element or not): the writing ends in
`std::logic_error`. No destroyed element is read and nothing past the end. Counted as the program's code here also: a
container of the program's own (its count, its elements and its iteration) and a getter's value destroyed after its
element is written. A list or a set of the library's whose elements' writing runs the program's code is
written over its nodes, each held from the start (package 1576): an element that code erases before its turn is not
written, one it adds is not written, the container is found again where it lies after each element, and the element
under way gone (erased, its container cleared, or the container destroyed where the writing finds its place again, as a
vector holding its record does when it grows by copying the records, a record whose move may throw or which has none,
with elements of the container still to write) ends the writing in `std::logic_error` (DESIGN 1514). One of std's is written from copies, as
[stringify](stringify.md) says. A getter must not destroy the value given to the call, nor erase an element of a
container of the program's own being written: its iteration is the program's code. Nor is such a container's
(a sequence's, a set's or a map's) `begin()`
or `end()` that moves or destroys what the writing stands in (grows the vector it lies in) caught: the writing goes on
inside the destroyed container, and the behaviour is undefined (DESIGN 1624). Another thread must not change the value
while it is written.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the name of the element |
| `value` | the value |
| `view` | (2) the view the `T`s are written through |

## Return value

The element; otherwise the [error](../error/README.md), `errc::unsupported_value`.

## Complexity

Linear in the size of the value.

## Exceptions

What the `describe` of `T` throws, and (2) the getters and value forms of the view: no element is made.
`logic_error`, "xml::stringify, xml::from: … gone", when the program's code empties or changes what holds a value
being written: an optional emptied, an element's index past its container's count, a record moved or a count changed
under a value that cannot be copied, the element of a library's list or set under way erased or its container cleared or
destroyed (How it works, above); no element is made.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

struct track {
    string title;
    int seconds = 0;

    void describe(field_list& f) {
        f.add("title", title);
        f.add("seconds", seconds).attribute();
    }
};

struct tagged {
    map<string, string> tags;

    void describe(field_list& f) {
        f.add("tags", tags);
    }
};

int main() {
    encoding::xml t = encoding::xml::from("track", track{"Intro", 95}).value();
    encoding::xml album = encoding::xml("album").push_back(t).push_back(t.set("seconds", "96"));
    println(album.to_string());
    println(encoding::xml::from("n", 7)->to_string());
    println(encoding::xml::from("t", tagged{}).error().message());
}
```

Output:

```text
<album><track seconds="95"><title>Intro</title></track><track seconds="96"><title>Intro</title></track></album>
<n>7</n>
/t/tags: an object of this kind (a map, a tuple, a variant, json) has no form in XML
```

## See also

- [stringify](stringify.md): the text of the element at once
- [as](as.md): the way back
- [writer::value](../xml-writer/value.md): a value written onto a stream
- [sgcl::encoding::xml](README.md)
