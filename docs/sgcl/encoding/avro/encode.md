[sgcl](../../README.md) › [encoding](../README.md) › [avro](README.md)

# sgcl::encoding::avro::encode

```cpp
template<class T>
static vector<byte> encode(const T& value, const avro_schema& s,
                           const mapper_view<T>& v = mapper_view<T>());
```

A value of `T` in the binary encoding of `s`: its view (`describe`, or the [mapper_view](../../core/mapper_view/README.md)
given) walked against the schema, each entry by the field of its name, a field the view lacks written as its
default. Numbers take the schema's type when it holds them (`int` into `long`, `float`, `double`; an enum's value as
its type has it, an unsigned 64-bit one's of 2^63 or more refused, as no `long` holds it), a text a
`string`, `bytes` or an enum's symbol, an empty `optional` the union's `null`, a text of digits a decimal (at most
3072 digits with the zeros of the schema's scale).

An entry's own view takes its place over that entry's values, through its `optional`s, pointers, containers and a
map's values, and the view of the call over every value of `T`. A value a view gives a value form (the
[mapper_view](../../core/mapper_view/README.md)'s unnamed entry: a number ten times, a number as its text, a record
as one value) is written as its getter gives it, by the schema's type at that place, a union's branch chosen by the
getter's value; a record whose view has no named entries so too, at the top as well; a record with named entries is
written by them. [avro_schema::of](../avro_schema/of.md) with the same view gives that schema. A form with a setter
alone writes the value as its type's own form does. A form over a map's key type is not applied: a key is its type's
text.

The program's code runs inside the walk — a view's getter, a type's `to_text`, a `describe` run on each object of a
class with virtual functions, a map key's `to_text` (whatever else the key's type has, a `to_json` among them), the
`size()`, `begin()` and iterator of a container of the program's own type — and may change the value it is written
from:

- An element of a `vector`, a `deque`, a `flat_set` or another container walked by its index (or what lies inside it,
  or a number or a string a view's value form stands over) whose container such code grows, shrinks, erases from or inserts into while the element is written throws
  `std::logic_error`, and so does an `optional` emptied while its value is written: nothing of the element is read
  again. A fixed array's elements never move; they throw only when what holds the array does.
- A container of the program's own type (neither the library's nor std's) runs the program's code when it is counted
  and iterated: what that code changes in the places the walk stands in throws as above, found after its count, before
  its iteration begins, after its `begin()` and again after its `end()`, before the container is touched again and before
  the walk reads an element of it or what follows it; a `begin()` that moves or destroys such a container itself (grows
  the vector it lies in) is found before its `end()` is called on it (DESIGN 1624, 1650). The walk's own test of the
  element it is inside finds that element again in such a container by its `size()` and its `begin()`, called one
  after the other with nothing between them: a `size()` that moves or destroys the container there is not found before
  that `begin()` runs on it. An iterator whose own step,
  dereference, comparison or destructor moves or destroys the container it goes over, or what holds it, is the
  program's defect, as with the iterators of std, and the behaviour is undefined (DESIGN 1651). A bytes value of such
  a type is counted, then its `data()` taken, the places found good after each before a byte is read.
- An object a `tracked_ptr` leads to is held while its fields are written: a getter that lets go of the pointer has
  the object written as it stood.
- A map of the library's (`map`, `sorted_map`, `ordered_map` and their multi forms, or a class derived from one) whose
  entries run the program's code (a value that is not a number, a string, an enum, bytes or a datetime, a value a
  view's value form stands over, or a key of a text type) is written entry by entry with the node of every entry held from the start: an entry such code erases
  before the walk reaches it is passed over, one it adds is not written, and an entry erased while its value is written
  (its last getter included: the node is asked after the entry, package 1576) throws `std::logic_error` before
  anything more of the value is read, its message's path naming the key from a copy made while the entry was there; the block's count is the entries written. Such a map moved by a copy (the element of a
  vector it lies in moved by the vector's growth) throws as the first item says, the walk being inside that element.
- A set and a list of the library's node containers (a `list`, a `forward_list`, the sorted, hashed and ordered sets
  and their multi forms, a class derived from one) whose elements' writing may run the program's code anywhere inside
  them (a getter or an entry's view in the elements' view, a view's value form, a type's own text or JSON, a container
  of the program's own, a record described object by object, a variant or a tuple) are written the same way, the node of
  every element held from the start (package 1576): an element such code erases before the walk reaches it is passed
  over, one it adds is not written, and the element being written, erased by its own code (its last getter included),
  throws `std::logic_error`; the block's count is the elements written.
- Any other set's, list's or map's elements (a set's or a list's whose elements run none of the program's code, a
  concurrent container's, a map of the program's own, a `flat_map`, a map whose key has its own JSON form) are written
  inside the container's own iteration: an element such code erases before the iteration meets it is not written, one
  it adds is written when the iteration meets it, and the block's count is the elements written. The record's own
  members changed by its getter are written as they are when the walk reaches them.
- A set's or a list's of std's whose elements a view's value form stands over (over the elements' type, or a type
  inside an `optional`, a `pair`, a `tuple`, an array or a `vector` of plain values) is written from copies of its
  elements, made first by the library with none of the program's code: the getter runs on a copy, and what the
  container held when its write began is written, whatever the getter erases or adds. A map of std's whose values a
  form stands over is copied first the same way, its keys' texts beside its values, and written from the copies in its
  own order (package 1576; in its keys' order before, each entry found again by its key): an entry the getter erases
  meanwhile is written as it stood, one it adds is not. This is how [protobuf::encode](../protobuf/encode.md) writes
  them.
- Not seen: an erase and an insert that leave a sequence's count and its element's place as they were, and an
  `optional` emptied and filled again (the walk goes on with the value there then, whole). A limit: an element such
  code erases from a map written inside its own iteration (a map of the program's own, a `flat_map`, a map whose key has
  its own JSON form), while it is written, or that map cleared or assigned then, is read after it was destroyed (a
  container of std's under a value form is not: it is written from copies, as the item above says) ([How it
  works](#how-it-works)); a `flat_set`'s, walked by its index, throws. So are the
  bytes of a type of the program's own that core reads through its iteration (one without `resize`, which core gives
  no `data()`), whose `begin()` or iterator empties what holds them: read on inside that iteration.

## How it works

The value is walked as its type's operations go, its depth held to 128 levels and what the thread's stack holds
([avro](README.md#how-it-works)). A union's branch is the first that takes the value's kind, found at once past 16
branches (the union keeps each type's first branch); an enum's symbol is found by a binary search past 16 symbols; a
field the view lacks takes its default's bytes, encoded once when the schema was parsed. The path of a value (its
fields' names, its items' indexes) is kept as links on the stack and written out only for the exception, so a deep or
wide value costs no text of paths.

The walk counts the calls of the program's code it makes. A record notes the count before its `describe` and its getters
run, and before each field it compares the count: when code ran since, the places the walk stands in are read again,
from the innermost object a pointer leads to inward — each open element's container's count and the element's place by
its index, each open `optional`'s value — and one that changed throws. A value whose fields run no code of the program
pays one comparison a field. A sequence is walked by its own iteration as before: an element's index and place are noted
as it is handed out, and found again by the index only after code ran (with the count and the element's place as they
were, the iteration's block is the one the index reads); a sequence whose elements run no code of the program (numbers,
strings, enums, bytes, datetimes) notes nothing. A map key's text that is not the library's own (a string's, a number's,
a boolean's) is made by its type's `to_text` and counted as code before the entry is written. Whether a container is the
program's own is told by its type's name when the walk reaches it (a few characters compared, a few nanoseconds a
container: a record of an array and a map some 2 % slower to write): a container of the library or of std pays nothing
more an element, and one of the program's own pays three readings of the places above (after its count, its `begin()`
and its `end()`) and core's test after each element (a thousand numbers in a range of the program's own take at most 5 %
longer to write than in a library vector, numbers in a map of its own 2 to 5 % longer than without those tests; DESIGN
1624, 1650, 1651). An object a pointer leads to is held by a tracked word on the walk's stack while it is written: a
level of a chain of pointers costs about 11 ns and some 210 bytes of stack more than it did (a record of eight links 11
to 12 % slower to write). A map of the library's whose entries run the program's code is walked by the words of its
entries' nodes, gathered in one pass of the map that runs none of the program's code (a word and two places an entry, on
one block the call's writer keeps for every map it holds, its room grown by doubling): before an entry is written its
node is asked whether the map still links it, and the step of the entry being written asks it again whenever the
program's code ran, so an entry erased meanwhile is passed over or, while it is written, throws; a map whose entries run
no code of the program is walked by its own iteration as before and pays nothing. Whether a value form stands over a
container's elements is read once a container, from the types alone. A set's or a list's of std's under one is copied
first: its numbers and texts into buffers of the call (the texts' bytes end to end, no allocation an element), an
element with parts into one block of copies; a map's of std's has its keys' texts copied end to end beside its values,
in one pass, no lookup an entry. A set and a list of the library's whose elements run the program's code are walked by
the words of their elements' nodes as such a map is (package 1576), the element being written a step that asks its node
again whenever the program's code ran. Whether they run it is read once a container, from the elements' type and the
views alone (each part of the type looked at once; a type of more than 64 parts is taken as one that runs it), as the
JSON, CBOR, protobuf and XML writers read it: a set or a list of records whose writing reaches none of the program's
code is walked by its own iteration and pays nothing an element. The entry of a map written by its own iteration, erased
by the code that writes it, cannot be told: that iteration hands out its entries one at a time with no owner, and a map
of the program's own has no node the library can hold.

## Parameters

| Parameter | Description |
|---|---|
| `value` | the value |
| `s` | the schema |
| `v` | the entries and their names; `T`'s own by default |

## Return value

The bytes.

## Complexity

Linear in the value.

## Exceptions

- `std::invalid_argument`, naming the field, when the value, or what a value form's getter gives, does not fit the
  schema: a text where it has an `int`, a number its type does not hold (an unsigned 64-bit enum's or integer's of
  2^63 or more), an empty `optional` where it has no `null`, a field with no entry and no default (or a default that does not encode), a
  decimal's text that is no number, has more fractional digits than the scale (but zeros), passes 3072 digits with
  the scale's zeros or a fixed's size; and when the value nests past 128 levels (as a cycle of pointers does) or past
  what the thread's stack holds (`"values nested past what the thread's stack holds"`).
- `std::logic_error`, naming the place, when the program's code changed a container or an `optional` the walk is
  inside while it was written (`"a container or an optional the walk is inside was changed by the program's code
  while it was written"`).
- What the program's code throws (a getter, a `to_text`, a `describe`).

No bytes are returned after an exception.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

struct user {
    string name;
    int64_t id = 0;
    optional<string> email;

    void describe(field_list& f) {
        f.add("name", name);
        f.add("id", id);
        f.add("email", email);
    }
};

int main() {
    auto schema = encoding::avro_schema::of<user>();

    auto bytes = encoding::avro::encode(user{"Bo", 300, nullopt}, schema);
    println(encoding::hex::encode(bytes));
}
```

Output:

```text
04426fd80400
```

## See also

- [decode](decode.md)
- [sgcl::encoding::avro](README.md)
