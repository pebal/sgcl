[sgcl](../../README.md) › [encoding](../README.md) › [xml](README.md)

# sgcl::encoding::xml::as

```cpp
template<class T> expected<T, error> as() const;                               // (1)
template<class T> expected<T, error> as(const mapper<T>& m) const;             // (2)
template<class V, class T> expected<V, error> as(const mapper<T>& m) const;    // (3)
```

This element as a value of a program's type `T`, described by `describe(field_list&)` and mapped as
[A program's types](README.md#a-programs-types) says, or of a type that is text (a number, a string, an enum, a
type with `to_text`/`from_text`), read from the element's text. `T` needs a default constructor.

1. By the default views of the types.
2. Through a [mapper](../../core/mapper/README.md) of `T`, as [parse](parse.md)`(text, m)` maps a root: an element
   with child elements is read into the entries whatever kind `T` is — a record, and a pair, a tuple, a fixed array or
   a container alike, what [from](from.md) writes for a view with a readable entry, by a described record's rules (a
   child no entry names passed over, an entry's child given twice read from the first, the children in any order) —
   and any other element as `T`'s kind reads it; a scalar's named entries are its representations, read from an
   element of exactly one of them, or from its own text in an element of text alone: the forms from writes. A value form keeps reading an element of text alone.
3. A `V` holding `T`s, each through `m` (taking part when `V` is not `T`).

The error has the path inside the element (`/point/@y`) and no place, as a tree holds no places in a document: no
line, no column, an offset of 0, and a `message()` of the path and the words. `xml()` is `errc::missing_field`. A
field's constraints (`min`, `max`, the lengths, `pattern`, `one_of`) are not checked: a program checks the value it
read with [validate](../validate.md).

## How it works

The first 32 levels of the value are read by calls on the thread's stack, the deeper ones on a stack of frames of
the reading's own in memory: records, optionals, pointers, fixed arrays, the sets (sorted, hashed, concurrent), a
`forward_list`, a `dynamic_array` and the immutable sequences (their elements made apart in a block of the reading's
and moved in whole at the end), the pointers of a `vector`, a `deque` and a `list`, and a setter's or a value form's
value made for it. The 512 elements of the nesting, not the thread's stack, bound such a nesting: a level read through
a pointer takes about 0.17 KB, the object read included; its frame and the holds of its element and of that object are
given back by the end of the reading. An object made for a pointer and a value made for a setter are held until they
are read whole, so that a setter that lets go of the program's last pointer to an object still being read does not
free it under the reading.

The pointers of a `vector`, a `deque` or a `list` read by frames lead to objects made first, one for each element of the
field's name, which the container holds while they are read; at the end the container is given them in order, and on a
failure the ones read whole before it. An element takes about 0.05 KB while it is read, its object included. A setter
called while they are read finds the new pointers in the container, and what it does to the container (an element
erased, cleared or added) is replaced when they are given to it: the container then holds every element read. At the
first 32 levels, read by calls, the container holds the pointers read so far, each added once its element is read
whole, and what a setter does to it stays.

The records by value of a `vector`, a `deque` or a `list` are read by calls inside the container's own reading, each
made apart and added once whole, as the first 32 levels read them: a setter that erases from the container or grows it
while an element is read gives what it gives there. So is a value read through a setter that has no value of its own to
make, inside the setter's call, and what lies below such a level, a container of pointers included. Each such level
below the first 32 asks for the stack left, about 0.9 KB a record and its vector in an optimized build (the 512 levels
fit on a thread of 512 KB, what macOS gives a thread other than the main one), and nesting too deep for the thread's
stack there is `errc::depth_limit`.

## Parameters

| Parameter | Description |
|---|---|
| `m` | (2–3) the mapper the `T`s are read through |

## Return value

The value; otherwise the [error](../error/README.md): `errc::type_mismatch`, `errc::out_of_range`,
`errc::missing_field`, `errc::depth_limit` (deeper than 512 elements, or past the stack left where the levels are read
by calls), and (2–3) `errc::invalid_value` (a setter's refusal) and `errc::unknown_field` (an element of a scalar's
representations that none of them names).

## Complexity

Linear in the size of the subtree.

## Exceptions

What the default constructor of `T` and its `describe` throw, and (2–3) the mapper's setters: the value read so far
is dropped. `logic_error`, "xml::parse, xml::as: … gone", when the program's code (a setter, a value form, a type's
`from_text`, a `describe` run on each object, a container of the program's own) empties the optional that holds a value
being read, at any level above it: nothing is written into what it destroyed, a container core fills included, but
for the limits of core's [A program's types](README.md#a-programs-types) names, and the value read so far is dropped.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

struct point {
    int x = 0;
    int y = 0;

    void describe(field_list& f) {
        f.add("x", x).attribute();
        f.add("y", y).attribute();
    }
};

int main() {
    auto shape = encoding::xml::parse("<shape><point x='1' y='2'/><point x='3' y='z'/></shape>");
    for (auto p : shape->children("point")) {
        auto v = p.as<point>();
        if (v) {
            println("{} {}", v->x, v->y);
        } else {
            println(v.error().message());
        }
    }
    println(encoding::xml("n", " 42 ").as<int>().value());
    println(shape->child("line").as<point>().error().code() == encoding::errc::missing_field);
}
```

Output:

```text
1 2
/point/@y: expected an integer, found "z"
42
true
```

A pair through a mapper of named entries, written as the element of them and read back from it:

```cpp
#include <sgcl/core.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

using interval = pair<int, int>;

int main() {
    const mapper<interval> m({{"from", &interval::first, &interval::first},
                              {"to", &interval::second, &interval::second}});
    encoding::xml e = encoding::xml::from("range", interval{3, 7}, m).value();
    println(e.to_string());
    auto back = e.as(m).value();
    println("{} {}", back.first, back.second);
}
```

Output:

```text
<range><from>3</from><to>7</to></range>
3 7
```

## See also

- [parse](parse.md): `parse<T>`, a document read into a value
- [from](from.md): the way back
- [field_list](../../core/field_list/README.md)
- [sgcl::encoding::xml](README.md)
