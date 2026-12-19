[sgcl](../../README.md) › [encoding](../README.md) › [cbor](README.md)

# sgcl::encoding::cbor::encode

```cpp
template<class T>
static expected<vector<byte>, error> encode(const T& value);                                // (1)
template<class V, class T>
static expected<vector<byte>, error> encode(const V& value, const mapper_view<T>& view);    // (2)
```

A program's value as CBOR ([RFC 8949](https://www.rfc-editor.org/rfc/rfc8949)) with its object graph whole, what Go's
`encoding/gob` and Java's serialization do for theirs, but shared objects and cycles kept: an object a
[tracked_ptr](../../core/tracked_ptr/README.md) reaches more than once — from two places, or from inside itself — is
written once, marked shareable (tag 28 of the value-sharing tags), and every other time as a reference to it (tag 29
and its index among the shareable values in the order written). An object reached once is written as it is, with no
tag. Two types at one address (an object and its base, or its first member) are two objects: each is written by its own
fields, and [decode](decode.md) makes two.

The form of each value, by its type in a [description](../../core/field_list/README.md): a type with `describe` a map of its
fields, keyed by their [numbers](../../core/field_list-field/number.md) where they have one and by their names where they have not, a
field [omit_empty](../../core/field_list-field/omit_empty.md) at its default left out; a container an array; a `vector<byte>` a byte
string; a map a map, an integer key an integer, a hash map's entries in the order of their keys' texts, so that the
bytes do not depend on the hash; a pair and a tuple an array; an `optional` and a `tracked_ptr` null or
the value; a string a text; an integer and an enum an integer (an unsigned type's as the unsigned integer it is); a `float` and a `double` the shortest float that holds
the value (the preferred serialization); a variant an array of its alternative — its [oneof](../../core/field_list-field/oneof.md) number,
its [tagged](../../core/field_list-field/tagged.md) name, or its index — and its value; a [json](../json/README.md) its CBOR. Every length
is definite. [decode](decode.md) reads it back.

The objects are counted first, in a walk of their own that holds each object a pointer leads to from where it meets it
to the end of the call. In that count an element of a vector, a deque or a fixed array, an optional's value and a
variant's alternative are open while it reads them by value, and so is a list's, a set's and a map's element of the
library's that it reads by core's checked walk, by the node that walk gives it with (a concurrent container's aside). Each time the program's code has run (a getter, a value
form, a type's own `to_text` or `to_json`, a type's `describe`), the count reads again, before it goes on, where each
open value lies and how many elements its container holds, and a change throws `std::logic_error`: an open element
moved, shifted or erased (an element of a list, a set or a map erased by its last field's getter included), its
container's count changed while it is open, an optional reset, a variant switched. It never reads the moved element
again and never goes on from another element's fields. An element erased or added while no
element of its container is open (by code that runs after the open element's last read, or outside the container) throws
nothing; nor does a [concurrent](../../concurrent/README.md) container that another thread changes (its elements are
never open by value) or an immutable one. A list's, a set's and a map's elements the count reads by calls are walked by
core's checked walk, which holds each node of a container of the library's for the walk: an element other than the one
the count is reading that the program's code erases meanwhile is passed over, never read, and one it adds is not given
to the count. Where the tables show that reading a container's elements runs none of the program's code (the library's
scalars and strings, a record read by a table made once with no getter, setter or value form, and the library's own
containers of such under any hash, equality and order, which no read of them
runs), the count takes core's own walk, which holds nothing.
What the count does not catch: an erase and an insert that leave the count and the open element's place as they were; a
change by the program's code, deeper than 16 open values under one object (16 levels of containers; an optional's value
and a variant's alternative open one each, a leaf of a type's own `to_text` or `to_json` included), to an open value
that is neither among the 16 nearest the object a pointer led to, or the value, nor among the 4 newest (the value the
count reads next and the three that hold it) nor, past them, among the values down to the nearest two elements of a
vector, a deque or a fixed array (the optionals and variants between them, at most 16 more), an open element of a list, a set or a map, whose node is read where it lies among these values, counted in none
of these bounds: a change made in place
there (an element added inside its container's buffer, the elements after the open one erased) is read on from that
value's old place while the count is deeper, and read again once it closes back to it, an object a pointer leads to in
between included, while a holder there that the program's code destroys (the open element or one before it erased, its
container emptied or moved to a new buffer, an optional reset, a variant switched) leaves the newest values inside
destroyed objects, the next test reads through them, and the behaviour is undefined (the process may end), which a
change of core lifts (an element handed out with its owner), not a longer test; and past what the thread's stack walks
by calls, a list's, a set's and a map's elements by value, kept as places and counted from the last, so a getter of a
later one that erases the earlier ones leaves them read from erased places. There a list or a set of the program's own
whose iterator gives its elements by value (a temporary at each step, gone when the step ends) is counted from copies
core makes of its elements by their copy constructor, held to the end of the call, one block a range; one whose elements
cannot be copied ends the call there with `std::logic_error` (DESIGN 1624). Nor has an element a place to keep there in
a map of the program's own whose iterator gives its entries by value, or in any container of the program's own whose
iterator gives a reference to what it holds itself ([field_list](../../core/field_list/README.md#rules) says what its
references may lead to).
A pointer is then counted by its object, a number, a text, an enum, or an optional, a pair, an array or a vector of them
from a copy, and anything else (a record) ends the call with `std::logic_error`. Nor does the count catch an element of a
container type the program writes itself (its `begin()`, its `size()` and its iterator its code) that its own code
erases while the count stands on it: such a container is counted on its own iteration, whose rule that erase breaks, and
the count cannot see it. That holds while core keeps no node of such a container's elements; lifting it takes a form
that finds each entry of such a map with `find` again by its key in the map's own order (its cost unmeasured), and for
any other such container nothing cheaper than a search of the whole container after each call of the program's code. The
writing that follows reads the elements by their indexes again, and a change the program's code makes while it writes is
not caught there. Nor is a container of the program's own (a sequence, a set or a map)
whose `begin()` or `end()` moves or destroys what the writing
stands in (grows the vector it lies in): the writing goes on inside the destroyed container, and the behaviour is
undefined (DESIGN 1624).

1. By the default views of the types.
2. Every `T` the value reaches through `view` ([mapper_view](../../core/mapper_view/README.md)): a map of the view's
   readable entries, by their numbers or their names, a record's and a pair's, a tuple's, a fixed array's or a
   container's alike, as [json](../json/stringify.md) writes an object of them; a `T` whose view has no named entries is
   its value form. A pair, a tuple, a fixed array or a container whose view has no readable entry (a
   [mapper](../../core/mapper/README.md)'s entries that only set) is written as its kind writes it. A scalar's named
   entries are its representations: the scalar is written as the map of the first readable one that
   [omit_empty](../../core/field_list-field/omit_empty.md) does not take out (an entry with omit_empty and an empty
   value is not written), alone, in the order of the view's entries, the others not written, and as its kind writes it
   where none is readable or omit_empty takes every readable one out. A getter, or a type's own `empty()`, that
   answers differently on a second call for the same value may leave the scalar written as an empty map, which
   [decode](decode.md) refuses. [decode](decode.md) through a mapper of the same
   entries reads each of them back, but a map whose view has no readable entry: it is written as the map, and its keys
   are no entries of the mapper, so a decode through that mapper passes each over and gives the map empty. Such a map is
   written under a view with a readable entry, or under no view for its type, to be read back.

## How it works

The objects are counted first in a walk of their own, which finds those reached more than once. In the writing that
follows the count, a vector's, a deque's (the library's or std's) and a fixed array's elements are written by their
index wherever writing an element may run the program's code, and no place inside an element is kept while that code
runs (a getter, a value form, a `to_text`, a `to_json`, a type's own `empty()` that `omit_empty` asks, the `describe()`
of a type described object by object, a view's getter over a value of any kind): the writing keeps the way to it, the
container and the index and each member below its parent, and finds it again after each such call. A getter that grows
the container has the rest of the element written from where it now lies; one that erases or inserts before it, from the
element the container holds at that index then. A vector shorter than its head fails the writing, `a vector shortened
while it was written`, its head written; the elements a callback adds past the count of the head are not written. An
element, an optional's value or a variant's alternative taken away while it is written (its index past the count, the
optional emptied, another alternative) is gone, and the writing throws `std::logic_error`. A record whose members are
numbers, booleans, strings, enums and json values alone, read in place with no view of the call for their types, finds
nothing again, and a vector, a deque or a fixed array of such records keeps no way to its elements and reads its count
once, as one of such values does; a member of any other kind (a container, a pointer, a record, a text type of the
program's) or a getter makes the record find its place again after it, and its container after each element. A getter
that is a function and gives a value whose writing runs the program's code (a record, a container, a value under a view)
has that value written from a copy the writing holds, a copy of the value made at each call. A map of the library's node
containers (the hashed, sorted and ordered maps and their multi forms, a class of the program's derived from one) whose
keys are strings, integers, booleans or text types, and whose entries run the program's code (a value's getter, value
form, `to_json` or `to_text`, or a key's `to_text`), is written holding the node of every entry from the start (DESIGN
1558): an entry that code erases meanwhile is passed over, its key and value never read, and one it adds is not written;
each key is written from a copy made while its entry is there, so code that erases the entry or gives its node another
key frees nothing the writing reads; and the entry being written is found again by its node after each such call and
once more after the entry is written: erased while it is written, its value's last getter included, it is gone, and the
writing throws `std::logic_error`. That costs 24 bytes an entry (its node's word and two places), on one block the
writing keeps for every map it holds and reserves to the map's count, the copy of one key at a time, and 48 bytes a
level of held maps, sets and lists open inside one another (the walk's state, two entries' room on the same block). A
set's and a
list's of the library's node containers (a list, a forward_list, the sorted, hashed and ordered sets and their multi
forms, a class of the program's derived from one) whose elements' writing runs the program's code are written the same
way, holding the node of every element from the start (package 1576): an element that code erases meanwhile is passed
over, one it adds is not written, the element being written, erased by its own code, throws `std::logic_error`, and the
array's head, written with the count the container had, is made the count of the elements written (24 bytes an element
on the same block). Such a set or list moved by a copy (a vector it lies in grown by copying its items) while it is
written throws `std::logic_error`, its last element's code included: nothing of the copy is taken for what was written,
by its position neither, since the code may have erased or added elements before it moved the container (package
1576). Another sequence's elements (a range of the program's own, a class of the program's derived from a
vector, a concurrent or a weak container's among them), a set's or a list's whose elements run none of the program's
code, and a map's that is not held (a map of the program's own, a flat map, a map whose keys have a JSON of their own,
or one whose entries run none of the program's code), are written inside the container's own iteration, which alone
keeps an element another actor may erase meanwhile, the head made the count written. A list's and a set's of std's (`std::list`, `std::forward_list`, `std::set`, `std::multiset`, the unordered
ones) whose elements' writing runs the program's code (a view of the call in force over their type, or over a type inside an optional, a pair, a tuple, an array or a vector
of them, which the writing looks for through the first element, at most 8 levels and 64 parts deep, copying past that: its getters) are written from copies of the elements made first, by core's walk, which runs none of the program's code; the
program's code then runs on the copies, with no iteration of std's open, and sees what the container held when the
writing began, whatever it does to the container meanwhile (DESIGN 1564). Texts, numbers, booleans and enums are
gathered into plain buffers of the call and given through one scratch element filled again for each element (a getter
must not keep the address of its argument past its return); the composite plain kinds are copied whole
([json::stringify](../json/stringify.md) gives the costs). A map of std's whose values' writing runs the program's code
is copied first the same way, its keys' texts beside its values (package 1576; core's found form before, which found
each entry again by its key), and written from the copies in its own order (a hash map's put in the order of its keys'
texts, as every hash map's): an entry that code erases meanwhile is written as it stood, one it adds is not written.
The graph tools
([debug_string](../debug_string.md), [diff_fields](../diff_fields.md)) take the same decision and the same copies. A
[range](../../core/range/README.md) of the library's iterates by the iterators it was made from, which may be the
program's code, so it is walked as a range of the program's own, under a view too, and not copied first as a list of
std's is; one over a single-pass iterator does not compile
([field_list](../../core/field_list/README.md#rules)). The program's
code an element runs (a leaf's own `to_json` or `to_text`, a getter, a key's `to_text`) may move the container itself,
the element of a vector it lies in being moved by the vector's growth: the writing finds the container's place again
after each such element. A held map, set or list that moved with its nodes (its move) is written on from where it lies;
one moved by a copy (a vector it lies in grown, its items copied, the old nodes destroyed with the old container)
throws `std::logic_error`, its last entry's or element's code included: once the program's code may have added or
erased entries before it moved the container, which entries of the copy were written cannot be told (DESIGN 1514; a
set or a list since package 1576). Where any other container
moved, the writing finds each element it has open by its position in the container and writes the rest from the
container where it now lies, past the elements written, only for a container whose iteration runs none of the program's
code: one of the library's own, told by its template's name from a closed list (`list`, `forward_list`, the flat maps,
the sorted, ordered and flat sets, the immutable vector, list, map and set, `dynamic_array`, `inplace_vector`, `slice`,
beside `vector` and `deque`), a map's keys strings, integers or booleans. Every other container so moved throws
`std::logic_error`, none of its code run to look for the element: a hash container (its copy need not keep the order); a
container of the program's own, a class of the program's derived from one of the library's that is not held, and a type
a program declares in namespace `sgcl` (its iteration and its count are the program's code); a
[range](../../core/range/README.md) over an iterator, a generator, a concurrent and a weak container; std's node
containers, `std::list`, `std::map` and the rest; a map whose keys have a JSON of their own; and a container gone. std's
vector and deque are found again through std's own member functions, which run the allocator's pointer type: one of the
program's whose operations throw ends the program inside std's and core's `noexcept` functions, a limit that stays until
core's element access lets such an exception through. A container not of the library's own whose count (its `size()`,
which the head of its array or map asks) moves it is found again after the count. A hash map is written so too, each
entry where the iteration gives it, and its entries' bytes are then put in the order of their keys' texts, under a head
of the entries written: the bytes of the map's iteration in key order, whatever the hash. A shared object first met
inside a hash map's entries is not written there but marked, held by the writing, and written where its mark falls once
the entries are in order, so that the shareable objects are numbered in the order the bytes hold them. That costs the
map's bytes once more, 48 bytes an entry with its key's text and 48 bytes a marked object, plain memory the thread lends
to the call and takes back when it ends, and an entry's bytes are moved once for each hash map around it whose iteration
gave its keys out of order, and once by the outermost one when an object was marked inside it.

Two cases the writing cannot find its place again in, and does not catch: a getter of the value of a
map that is not held (a map of the program's own, a flat map, a map whose keys have a JSON of their own), that erases
that element itself (the container's iteration does not keep the element it stands on), and a getter that is a function returning a reference into its object, of a value that cannot
be copied, when the program's code below it moves the object (a reference cannot be told from a value, and such a value
cannot be held as a copy). Each reads a destroyed element. They hold until core's iteration and its getters give the
writing a way to find such an element again (DESIGN 1510); until then a program's getter must not do either.

## Parameters

| Parameter | Description |
|---|---|
| `value` | a value of a described type, or of any type a field may have |
| `view` | (2) the view the `T`s are written through |

## Return value

The bytes, or the [error](../error/README.md) `unsupported_value` for values nested past 1000 levels, a limit of
the data, not of the thread's stack, and, below a set, a map, a list or another sequence written by its own iteration
(a range of the program's own among them), with `nesting too deep for the thread's stack
(in a set, a map or a getter's value, written by calls)` where the thread's stack runs low; and for an object given as `*p` that a pointer inside it leads back to: [decode](decode.md) makes a
value, not an object a pointer could refer to, so such a graph is encoded through the `tracked_ptr` `p` itself; and
for a variant left valueless by an exception (`valueless_by_exception()`), which holds no alternative to write; and,
with `a vector shortened while it was written`, for a vector or a deque the program's code shortened under the
writing, its head written with the count it had.

## Complexity

Linear in the values under the value, each object once, and in a hash map its entries sorted by their keys, each entry's
bytes moved once for each hash map around it; the objects are counted first in a walk of their own, which holds each
object it counts until the call returns, a word for each in a vector that doubles past the first 16. That walk takes
the decision of the copies above as [debug_string](../debug_string.md)'s does: a list's, a forward_list's or a set's
composite elements under such a view are copied twice, one copy after the other, by that walk and by the writing, and a
map's composite values are copied whole, with its keys' texts, into a block of their count by that walk before the
writing's one scratch value. The first 32 levels
are written by calls and the ones below them by a stack of the writer's own, which holds each object a pointer leads to
while its value is written, and keeps the way to each level, about 195 bytes for a record and the pointer to it: the
1000 levels fit on a thread of 128 KB. A set's, a map's, a list's and another sequence's elements (a range of the
program's own and a class of the program's derived from a vector among them) are written inside the container's own
iteration (a map held entry by entry, above, in its held walk), by calls, a level of about 230 bytes of the thread's
stack through a list or a sequence made apart; through a held map about 1.2 KB a record, its map and the pointer to it,
the held walk's state among them (1.0 KB before it, DESIGN 1558): 50 such records take 61 KB, and a thread of 128 KB
writes 81, refusing the deeper ones; about 0.8 KB a record and a range of the program's own: 40 such records take 32 KB,
and 200 are refused on a thread of 128 KB.

## Exceptions

- `logic_error` when the program's code the writing calls (a getter, a value form, a `to_text`, a `to_json`, a type's
  own `empty()`) takes away the element of a vector or a deque being written, empties the optional or changes the
  variant it lay in, or moves a container being written by its own iteration that is not one of the library's own (a
  hash container, a container of the program's own or a class derived from one of the library's that is not held, a
  `range` over an iterator, a generator, a concurrent or a weak container), moves by a copy a map or a hashed set
  written holding its nodes with entries of it still to write, or erases the entry or element being written of such a
  map, set or list, its last read included (How it works, above).
- `logic_error` when the program's code changes a container while the count has one of its elements open, an
  optional or a variant while the count reads its value (above).
- `logic_error` where the count, past the thread's stack, keeps the elements of a container of the program's own
  whose iterator gives no place in it, and they cannot be copied (above).
- What the description throws.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

struct node {
    string name;
    vector<tracked_ptr<node>> next;

    void describe(field_list& f) {
        f.add("name", name).number(1);
        f.add("next", next).number(2);
    }
};

int main() {
    tracked_ptr shared = make_tracked<node>(node{"shared", {}});
    tracked_ptr root = make_tracked<node>(node{"root", {shared, shared}});
    shared->next.push_back(root);   // a cycle
    auto bytes = encoding::cbor::encode(root).value();
    println(encoding::cbor::parse(bytes)->to_string());
}
```

Output:

```text
28({1: "root", 2: [28({1: "shared", 2: [29(0)]}), 29(1)]})
```

A pair through a view of two named entries, a map of them, and the same pair through a mapper whose entries only set,
the pair as an array:

```cpp
#include <sgcl/core.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

using interval = pair<int, int>;

int main() {
    const mapper<interval> both({{"from", &interval::first, &interval::first},
                                 {"to", &interval::second, &interval::second}});
    const mapper<interval> setters({{"from", &interval::first}, {"to", &interval::second}});
    auto named = encoding::cbor::encode(interval{3, 7}, both).value();
    println(encoding::cbor::parse(named)->to_string());
    auto plain = encoding::cbor::encode(interval{3, 7}, setters).value();
    println(encoding::cbor::parse(plain)->to_string());
}
```

Output:

```text
{"from": 3, "to": 7}
[3, 7]
```

## See also

- [decode](decode.md)
- [to_bytes](to_bytes.md): a CBOR value's bytes
- [protobuf](../protobuf/README.md): the fields by their numbers, without the graph
- [sgcl::encoding::cbor](README.md)
