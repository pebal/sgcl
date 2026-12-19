[sgcl](../../README.md) › [encoding](../README.md) › [protobuf](README.md)

# sgcl::encoding::protobuf::encode

```cpp
template<class T>
static vector<byte> encode(const T& message);                                // (1)
template<class T>
static vector<byte> encode(const T& message, const mapper_view<T>& view);    // (2)
```

The message in the wire format by the [rules](README.md#rules): its fields of a [number](../../core/field_list-field/number.md) in the
order of the numbers, each by its type, the unknown fields [kept](../../core/field_list/keep_unknown.md) after them. A field
with no number is not written, nor a [oneof](../../core/field_list-field/oneof.md) whose variant is valueless by an exception: it is
written as a oneof with no alternative set, left out ([to_json](to_json.md) leaves it out the same way). Messages go 128 deep inside one another at most ([decode](decode.md) takes 100 by
default): a cycle of `tracked_ptr` is refused there instead of being walked without end. The depth takes memory on the
heap, not the thread's stack, save through a getter whose value cannot be copied and through a set, a map or a list:
their elements are written inside the container's walk (its own iteration, or over its held nodes, below), by calls,
and so is what lies below them, with
`invalid_argument`, "messages nested too deep for the thread's stack (in a set, a map or a list, written by calls)",
where the stack runs low under them ([How it works](README.md#how-it-works)). A hashed map's entries are written in
the order of their keys' texts, put in it after the map's walk. A set, a list and a map of the library's node
containers (a list, the sorted, hashed and ordered sets and maps and their multi forms, a class of the program's
derived from one) whose elements' or entries' writing may run the program's code (a getter, a value form, a type's
`to_text`) are walked by the held nodes of their elements, never by their own iteration (DESIGN 1558; package 1576): an
element erased before the walk reaches it is passed over, one added is not written, and an element erased while it is
written, its last getter's code included, or the container moved by a copy (a vector it lies in grown by copying its
items) while it is written, its last element's code included, ends the call in `std::logic_error`, nothing read from the erased element ([How it works](README.md#how-it-works)). A map of std's
whose values' writing runs such code is copied first, its keys' texts and its values, and written from the copies in
its own order: an entry the code erases meanwhile is written as it stood, one it adds is not. An element of a `vector`, a
`deque` or a fixed array that such code changes while the element is written goes on from where it lies after a growth,
from what the container holds at its index after an erase or an insert in front of it; an index past the count, an
`optional` emptied or a oneof switched to another alternative while its value is written is a value gone, and the
call ends in `std::logic_error`, nothing read from where the value lay. A bytes field of a sequence type of the
program's own is read as such code: its count and its `data()`, the place found again after each. An element such code
erases from a container written by its own iteration (a concurrent one, a range over an iterator, a generator, the
program's own, a `flat_map`, a map whose keys have a JSON form of their own), while it is written is a limit: it is
read after, destroyed; so are the bytes of a
sequence type of the program's own that core reads through its iteration (one without `resize`), whose `begin()` or
iterator empties what holds them ([How it works](README.md#how-it-works)). So is a container of the program's own
(a sequence, a set or a map)
whose `begin()` or `end()` moves or destroys what the writing stands in (grows the vector it lies in): the writing
goes on inside the destroyed container, and the behaviour is undefined (DESIGN 1624).

1. By the default views of the types.
2. Through a [view](../../core/mapper_view/README.md) of `T`, every `T` the message reaches: the view's readable
   entries by their numbers ([field_options](../../core/field_options.md)`::number`), a computed one by its getter. A
   message of a type whose view has no named entries is written as its value form, the field the value's own type
   (a relation by its id). A value of a kind that is no message (a number, a text type, a container) is
   written as its kind writes it whatever the named entries of its view, which are no fields of the wire format: two
   readable, one or none (the forms json and xml write by them are none of protobuf's). A value that a view gives a
   value form with a getter (an entry's own view over that entry's values, in its `optional`s, containers and a map's
   values) is written as the getter gives it, the field the getter's value's type: a repeated field of numbers
   packed by that type (a form giving a `double` packed fixed64), of strings one occurrence an element.

## Parameters

| Parameter | Description |
|---|---|
| `message` | a value of a type with `describe` |
| `view` | (2) the view the messages of `T` are written through |

## Return value

The bytes; none for a message whose every field is its default.

## Complexity

Linear in the size of the message, and in its depth for the lengths of the messages inside one another; n log n in
the entries of a hashed map, sorted by their keys.

## Exceptions

- `invalid_argument` when messages nest deeper than 128 (a cycle of `tracked_ptr`, a chain too deep).
- `invalid_argument`, "protobuf::encode: the field "rows" of T: …", for a message with a field of a type protobuf has
  no form for ([Rules](README.md#rules)): a list or a map inside a list, a map's value, an `optional` or a pointer ("a
  repeated field inside another", "a map inside another field"), a pair, a tuple, a json value, a variant with no
  oneof, a oneof over a field that is no `optional` of a variant. Decided from the types the description and the view
  give, at each message the call meets, before its first field is written: the same whatever the field holds. A oneof's
  alternative is decided when it is the one set.
- What the description throws.
- (2) `invalid_argument` for a message of a type with no default view that no view given reaches.
- (2) `invalid_argument` when the thread's stack runs short under getters whose values cannot be copied, nested
  inside one another on the way to messages ([How it works](README.md#how-it-works)).
- `invalid_argument` when the thread's stack runs short under sets, maps or lists of messages nested inside one
  another ([How it works](README.md#how-it-works)).
- `logic_error`, "protobuf::encode: … gone", when the program's code (a getter, a value form, a type's `to_text`, a
  `describe` run on each object, a container of the program's own, a bytes field's count and `data()` among them, a
  getter's value destroyed after its callback) empties or changes what holds a value being written: an `optional`
  emptied, a oneof switched, an element's index past its container's count. No bytes are returned.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

struct point {
    int32_t x = 0;
    int32_t y = 0;
    vector<int32_t> tags;

    void describe(field_list& f) {
        f.add("x", x).number(1).zigzag();
        f.add("y", y).number(2);
        f.add("tags", tags).number(3);
    }
};

int main() {
    println(encoding::hex::encode(encoding::protobuf::encode(point{-1, 0, {1, 2, 300}})));
}
```

Output:

```text
08011a040102ac02
```

A type of another library, numbered by a view:

```cpp
#include <sgcl/core.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

struct reading {
    int32_t sensor = 0;
    double value = 0;
};

int main() {
    auto m = mapper<reading>({
        {"sensor", &reading::sensor, &reading::sensor, {.number = 1}},
        {"value", &reading::value, &reading::value, {.number = 2}},
    });
    auto bytes = encoding::protobuf::encode(reading{7, 0.5}, m);
    println(encoding::hex::encode(bytes));
    println("{}", encoding::protobuf::decode(bytes, m)->value);
}
```

Output:

```text
080711000000000000e03f
0.5
```

## See also

- [decode, merge](decode.md)
- [to_json](to_json.md)
- [sgcl::encoding::protobuf](README.md)
