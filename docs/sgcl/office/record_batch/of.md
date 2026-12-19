[sgcl](../../README.md) › [office](../README.md) › [record_batch](README.md)

# sgcl::office::record_batch::of

```cpp
template<class R>
static expected<record_batch, error> of(const R& rows);                             // (1)
template<class R, class T>
static expected<record_batch, error> of(const R& rows, const mapper_view<T>& v);    // (2)
```

A batch of values of `T` (a vector, a slice, an array: any contiguous range): a column an entry of `T`'s view, a
row a value. Numbers are columns of their own width (`int` an `int32`, `double` a `float64`), booleans
`boolean`, texts `utf8`, [datetimes](../../time/datetime/README.md) `timestamp`s of microseconds in UTC, bytes
`binary`; an `optional` makes its column nullable; a vector is a `list`, a `std::array<T, N>` a `fixed_size_list` of
N (of bytes a `fixed_size_binary` of N), a described record a `struct_`, a map a `map`. The shape of the type is read
from a default value of it (its containers probed with one default element, a fixed array by its first); an array of
no elements is shaped without one, so its element may be a number, bytes or another array, not a container or a
record. The type and each value are walked by a call a level, 32 levels at most: a batch of 32 levels is made with
about 22 KB of a thread's stack in an optimized build (70 KB with assertions). A record of a type described object by
object (one with a virtual function) is described into a field list of about 2 KB, one a level, on the heap, made once
a call and reused by every value after.

1. Through `T`'s own view: its `describe(field_list&)`.
2. Through the [mapper_view](../../core/mapper_view/README.md) given.

## How it works

A map is written in the order of its keys' texts, equal texts in the map's order. A map's key is a string, an
integer, a `bool` or a type with a text form (`to_text` and `from_text`), which may have a JSON form too. Each key is
written as its text into the map's key column of UTF-8 strings (an integer's decimal digits, `true` or `false`, a text
type's `to_text`), which [rows_as](rows_as.md) reads back through the key type's own reading; the value column's
shape is read from one default value the map's type makes, with no key made. A map whose
key is a string, an integer or a `bool` and whose values run none of the program's code (numbers, `bool`s, strings,
enumerations, and records, optionals and the library's and std's containers of them, each record of a view without
getters, described once) is walked by its entries' places: a sorted map of strings as it lies, any other with a view
of each key's text and its value's place, 24 bytes an entry, kept for the call. Every map of std is one of these: a
container of std holds plain values only. So is a map of the program's own type whose values run none of the
program's code: its places are gathered through its own iteration, in a list that grows with what the iteration
gives, whatever its `size()` says. A map of the library's (`map`, `sorted_map` and their kin) whose values run the
program's code (a text type, a getter, a record described object by object), under a key that is a string, an
integer, a `bool` or a text type, is written with each entry's node held: the nodes are gathered first, 40 bytes an
entry of plain memory and a word an entry of managed memory, reserved once a map, and the keys' texts copied (a text
type's made by its `to_text`, the program's code), all freed when the call ends; the entries are put in their order,
and each entry is asked whether it is still in the map, and its key whether it is still the one gathered, before it
is written. Any other map (a key of a type with a JSON form, a map of the program's own type whose values run the
program's code, an immutable map) goes through core's key order, which holds an immutable map's version whole, finds
the entries of a map of the program's again by their keys (or writes copies of them) and holds each entry of a map
of the library's. A list or a set of the library's whose elements run the program's code is written the same way,
each element's node held; any other list or set (one whose elements run none, one of std, whose elements are plain,
one of the program's own type) inside its own iteration.

The checks cost a batch of a flat record of four fields about 9 to 14 % of its time against a walk that checks
nothing. Holding the nodes of a list's or a set's elements costs about 12 ns an element, of a map's entries about
16 ns an entry (its key's text copied and compared again after the program's code), and 20 to 65 ns a container
beside a walk inside the container's own iteration (records of a number and a text type, 4 and 1000 entries); peak
memory is unchanged but for the 24 bytes an entry, or the 40 bytes and the key's text, the order keeps.

The program's code the walk runs (a getter, a text type's `to_text`, the `describe` of a type described object by
object) may change the values being written. After it, before anything is read again, the walk finds every place it
is inside where it was: `rows`, whose data and size are read again, each vector, deque or array one of whose elements
is open, by its count and its first element's place, each list, set or map of the library's one of whose elements is
open, by whether that element is still in it, and each optional whose value is open. A change there is a mistake of
the program and throws `std::logic_error`: no destroyed value is read, nothing is written from another element's
fields. A change ahead of the walk is written as it is then: a vector grown before it is reached is written grown; an
element a list, a set or a map of the library's lost before it is reached is passed over, and one it gained during
the call is not written. An entry of a map of the library's given another key before it is reached (its node taken
out, its key changed through the node handle and put back) is passed over as one erased and added again: the map is
written in the order of the keys it had when the walk gathered them. An entry whose key is a text type is not read
again (its `to_text` is the program's code): its text is the one made when the walk gathered the keys.

What the test does not see, so the program's code must not do it:

- Erase an element and insert another so that the vector keeps its count and its data where they were: the element
  then at that index is written, whole and alive, and no error says so.
- Erase the entry being written from a map walked by core's key order (a key of a type with a JSON form, a map of
  the program's own type whose values run the program's code): core gives the walk no hold of the element it stands
  in. Lifting it takes core's key order handing each entry's node to the walk, and a JSON-form key's text made
  through the key's table. The code may erase such a map's other entries, which are passed over, and add entries,
  which are not written. A list or a set of the program's own type: its iteration is its code, and what it does to
  the element being written is the type's.
- Free, from a getter, the memory its object owns through a pointer and return a reference into it.
- Grow or shrink the container of rows given as a view of it (a `slice`, a `span`): the view shows the container's
  memory as it was when the view was made, and the rows read are then destroyed objects. Rows given as a view are
  written as they are when nobody changes their container during the call.
- Change the value from the operations of a sequence type of the program's own (its `size()`, `begin()` or
  iterator), or erase from it the element being written: the walk cannot tell such a type from the library's and
  std's, so it does not count them as the program's code. A bytes column of such a type is the exception: its
  `size()` and its `data()` are counted, and the places found where they were after each before a byte is read; one
  core reads through its iteration (a type without `resize`, which core gives no `data()`) is read inside it, where
  what its `begin()` or iterator changes is not seen.

## Parameters

| Parameter | Description |
|---|---|
| `rows` | the values |
| `v` | the entries' names and how they are read |

## Return value

The batch, or the [error](../error/README.md): `type_mismatch` for a type with no view or an entry Arrow has no
type for, an array of no elements whose element holds a container or a record, or an entry nested deeper than 32
levels (a type that holds itself).

## Complexity

Linear in the values and their entries, and n log n in the n entries of a map whose order is not that of its keys'
texts.

## Exceptions

`std::logic_error` when the program's code the walk runs changes `rows`, a container whose element is being written
or an optional whose value is being written (see How it works); no batch is made.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/office.h>

using namespace sgcl;

struct reading {
    string station;
    double celsius = 0;
    optional<int> wind;
    vector<int> hours;

    void describe(field_list& f) {
        f.add("station", station);
        f.add("celsius", celsius);
        f.add("wind", wind);
        f.add("hours", hours);
    }
};

int main() {
    vector<reading> readings = {{"Oslo", -3.5, 4, {6, 12}}, {"Rome", 14.25, nullopt, {}},
                                {"Lima", 19, 11, {9}}};
    auto batch = office::record_batch::of(readings).value();

    for (const auto& f : batch.schema()) {
        println("{} nullable {}", f.name, f.nullable);
    }
}
```

Output:

```text
station nullable false
celsius nullable false
wind nullable true
hours nullable false
```

## See also

- [rows_as](rows_as.md): the other way
- [sgcl::office::record_batch](README.md)
