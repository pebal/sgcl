[sgcl](../../README.md) › [encoding](../README.md) › [json](README.md)

# sgcl::encoding::json::stringify

```cpp
template<class T> static expected<string, error> stringify(const T& value);                    // (1)
template<class T> static expected<string, error> stringify(const T& value, const style& s);    // (2)
template<class V, class T>
static expected<string, error> stringify(const V& value, const mapper_view<T>& view);          // (3)
template<class V, class T>
static expected<string, error> stringify(const V& value, const mapper_view<T>& view,           // (4)
                                         const style& s);
```

The text of a program's value, Go's `json.Marshal` of a struct: `T` is a type described by its fields
([field_list](../../core/field_list/README.md)) or any kind a field may have — a number, a string, a container, a
[json](README.md) — and the text is the one Go writes, the fields in their order. The maps and the sets of hash
keep their keys sorted by their text, as Go sorts the keys of a map, unless `style::sort_keys` is false; a sorted
or ordered container is written in its order. A hash set's elements are sorted by their compact text in every
style, each written once. A float is written with its own shortest digits, `0.1` for `0.1f`.

1. The text, compact.
2. The text in the [style](../json-style.md) `s`.
3. The text through a [view](../../core/mapper_view/README.md) of `T`: every `T` the value reaches — the value itself, a
   field, an element, the object behind a pointer — is written as the object of the view's readable entries (a computed
   one by its getter), or as its value form where the view has no named entries
   ([as_value](../../core/mapper_view/as_value.md)). A pair, a tuple, a fixed array and a container are written as the
   object of the view's readable entries as a record is; one whose view has no readable entry (a
   [mapper](../../core/mapper/README.md)'s entries that only set) is written as its kind writes it. A scalar's named
   entries are its representations: the scalar is written as the object of the first readable one that
   [omit_empty](../../core/field_list-field/omit_empty.md) does not take out (an entry with omit_empty and an empty
   value is not written), alone, in the order of the view's entries, the others not written, and as its kind writes it
   where none is readable or omit_empty takes every readable one out. A getter, or a type's own `empty()`, that
   answers differently on a second call for the same value may leave the scalar written as `{}`, which
   [parse](parse.md) refuses. Every other type by its own default view.
   [parse](parse.md) through a mapper of the same entries reads each of them back, but a map whose view has no readable
   entry: it is written as the map, its keys are no entries of the mapper, and a parse through that mapper skips each
   and gives the map empty. Such a map is written under a view with a readable entry, or under no view for its type, to
   be read back.
4. The same in the style `s`.

## How it works

A vector's and a deque's elements — the library's `vector` and `deque`, std's `std::vector` and `std::deque` — are
written by their index at every level, the count read again before each, wherever writing an element may run the
program's code (a getter, a value form, a `to_json`, a type's own `empty()` that `omit_empty` asks, the `describe()` of
a type described object by object), so that no element's place is kept while it runs; std's are found again through
std's own member functions, which run the allocator's pointer type: one of the program's whose operations throw ends the
program inside std's and core's `noexcept` functions, a limit that stays until core's element access lets such an
exception through. One whose elements run none — numbers, booleans, strings, enums and json values, or records of such
members read in place, with no view of the call for their types — is written by its own iteration, its count read once.
A map of the library's node containers (the hashed, sorted and ordered maps and their multi forms, a class of the
program's derived from one) whose keys are strings, integers, booleans or text types, and whose entries run the
program's code (a value's getter, value form, `to_json` or `to_text`, or a key's `to_text`), is written holding the node
of every entry from the start (DESIGN 1558): an entry that code erases meanwhile is passed over, its key and value never
read, and one it adds is not written; each key is written from a copy made while its entry is there, so code that erases
the entry or gives its node another key frees nothing the writing reads; and the entry being written is found again by
its node after each such call and once more after the entry is written: erased while it is written, its value's last
getter included, it is gone, and the writing throws `std::logic_error`. That costs 24 bytes an entry (its node's word
and two places), on one block the writing keeps for every map it holds and reserves to the map's count, the copy of one
key at a time, and 48 bytes a level of held maps, sets and lists open inside one another (the walk's state, two
entries' room on the same block). A set's and a list's of the library's node containers (a list, a forward_list, the sorted, hashed and
ordered sets and their multi forms, a class of the program's derived from one) whose elements' writing runs the
program's code are written the same way, holding the node of every element from the start (package 1576): an element
that code erases meanwhile is passed over, one it adds is not written, and the element being written, erased by its own
code, throws `std::logic_error`; 24 bytes an element on the same block. Such a set or list moved by a copy (a vector
it lies in grown by copying its items) while it is written throws `std::logic_error`, its last element's code
included: nothing of the copy is taken for what was written, by its position neither, since the code may have erased or
added elements before it moved the container (package 1576). Another sequence's elements (an immutable
one's, a `dynamic_array`'s, a range of the program's own, a class of the program's derived from a vector, a concurrent
or a weak container's), a set's or a list's whose elements run none of the program's code, and a map's that is not held
(a map of the program's own, a flat map, a map whose keys have a JSON of their own, or one whose entries run none of
the program's code), are written inside the container's own iteration, which alone keeps an element another actor may
erase meanwhile (a concurrent or a weak container's): such an element is written as the iteration meets it, or not at
all. A list's and a
set's of std's (`std::list`, `std::forward_list`, `std::set`, `std::multiset`, the unordered ones) whose elements'
writing runs the program's code (a view of the call in force over their type, or over a type inside an optional, a pair, a tuple, an array or a vector
of them, which the writing looks for through the first element, at most 8 levels and 64 parts deep, copying past that: its getters) are written from
copies of the elements made first, by core's walk, which runs none of the program's code; the program's code then runs
on the copies, with no iteration of std's open, and sees what the container held when the writing began, whatever it
does to the container meanwhile (DESIGN 1564). Texts, numbers, booleans and enums are gathered into plain buffers of the
call (the texts' bytes end to end in one buffer that grows by doubling, at most twice what it holds, and where each
ends, 8 bytes an element; the numbers as values) and given to the
program's code through one scratch element of the type, filled again for each element (no object and no allocation an
element; a getter must not keep the address of its argument past its return); an optional, a pair, a tuple, an array or
a vector of them is copied whole into a managed block of n elements. At 1000 names of 27 characters the list costs about
1.8 times the time of the same list written in place (the gathering reads each name's characters, which a getter
reading only the size never touches in place), at 16 about 2.1 times (a container's fixed cost); a list of numbers about 1.2 times. A map
of std's whose values' writing runs the program's code is copied first the same way, its keys' texts end to end in one
plain buffer beside its values (package 1576; core's found form before, which found each entry again by its key), and
written from the copies in its own order (a hash map's put in the order of its keys' texts where `sort_keys` asks, as
every hash map's): an entry that code erases meanwhile is written as it stood, one it adds is not written. At 1000
entries of a short string read through a value form it costs about 2.9 times the same map written with no view, at 16
about 1.4 times (the found form: 8.3 and 1.5 times). The graph tools
([debug_string](../debug_string.md), [diff_fields](../diff_fields.md)) take the same decision and the same copies. A
[range](../../core/range/README.md) of the library's iterates by the iterators it was made from, which may be the
program's code, so it is walked as a range of the program's own, under a view too, and not copied first as a list of
std's is; one over a single-pass iterator does not compile
([field_list](../../core/field_list/README.md#rules)).
The program's code an element runs (a leaf's own `to_json` or `to_text`, a getter, a key's `to_text`) may move the
container itself, the element of a vector it lies in being moved by the vector's growth: the writing finds the
container's place again after each such element. A held map, set or list that moved with its nodes (its move) is
written on from where it lies; one moved by a copy (a vector it lies in grown, its items copied, the old nodes destroyed
with the old container) throws `std::logic_error`, its last entry's or element's code included: once the program's code
may have added or erased entries before it moved the container, which entries of the copy were written cannot be told
(DESIGN 1514; a set or a list since package 1576). Where any other container moved, the writing finds each element it
has open by its position in the container and writes the rest
from the container where it now lies, past the elements written, only for a container whose iteration runs none of the
program's code: one of the library's own, told by its template's name from a closed list (`list`, `forward_list`, the
flat maps, the sorted, ordered and flat sets, the immutable vector, list, map and set, `dynamic_array`,
`inplace_vector`, `slice`, beside `vector` and `deque`), a map's keys strings, integers or booleans. Every other
container so moved throws `std::logic_error`, none of its code run to look for the element: a hash container (its copy
need not keep the order); a container of the program's own, a class of the program's derived from one of the library's
that is not held, and a type a program declares in namespace `sgcl` (its iteration and its count are the program's
code); a [range](../../core/range/README.md) over an iterator, a generator, a concurrent and a weak container; std's
node containers, `std::list`, `std::map` and the rest; a map whose keys have a JSON of their own; and a container gone.
A hash map written sorted is written so too, each entry where the iteration gives it, and its entries' text is then put
in the order of their keys in place: the text Go writes, the same bytes whatever the hash. That costs the map's text
once more and 32 bytes an entry with its key's text, plain memory the thread lends to the call and takes back when it
ends, and an entry's text is moved once for each hash map around it whose iteration gave its keys out of order, as a
hash set's elements are.

## Parameters

| Parameter | Description |
|---|---|
| `value` | the value to write |
| `s` | how the value is written |
| `view` | the view the `T`s are written through; a mapper is one |

## Return value

The text, or an [error](../error/README.md) where a value has no text: `unsupported_value` with the path of the value,
for NaN or an infinity, an enum's value past its names, nesting past 512 (a cycle of pointers, through sets too),
`nesting too deep for the thread's stack (in a set, a map or a getter's value, written by calls)` where the stack
runs low under the levels written by calls (below: a set's, a map's, a list's and another sequence's, a range of the
program's own among them), a
variant field without `tagged()`, or a record of a type with no default view that no view given reaches; in a sorted
hash set the index is the element's among those written up to it, the writing stopping there, and in a hash map
written sorted the path is that of the first entry that fails in the map's own order, the order its iteration gives,
not the order of the keys, the writing stopping there too. The error has no place, there being no text it was read
from: no line, no column and an offset of 0, and its `message()` is the path and the words,
`/x: NaN is not a JSON number`.

## Complexity

Linear in the size of the text, and in a hash map written sorted its entries sorted by their keys, and each entry's text
moved once for each hash map around it. The first 32 levels are written by calls and the ones below them by a stack of
the writing's own, about 225 bytes a level with the objects it holds, the way kept to each level and the text: records,
vectors and deques of the library and of std, fixed arrays, tuples, optionals, pointers, variants, and a view's getters
and value forms (a getter's value held until it is written). The 512 levels a value may nest that way fit on a thread of
128 KB. A set's, a map's, a list's and another sequence's levels below the first 32 (a range of the program's own and a
class of the program's derived from a vector among them) are written by calls, and so is what lies below them, and the
value of a getter that cannot be copied inside the getter's call. Such levels take the thread's stack, about 0.63 KB a
record and its held map (the held walk's state among it; 0.4 KB before it, DESIGN 1558), 0.43 KB a record and its
sequence and 0.5 KB a record and a range of the program's own in an optimized build: 100 records nested through held
maps take 63 KB, and a thread of exactly 128 KB writes 153 of the 256 that the 512 levels allow through them and 230
through sequences, refusing the deeper ones; 200 fit through a range of the program's own.

An object a pointer leads to is held while its value is written: a getter, a value form or a `to_json` that lets go of
the program's last pointer to it does not end it under the writing, which writes it as it stood and then leaves it to
the collector. No place inside an element of a vector, a deque or a fixed array is kept while the program's code runs (a
getter, a value form, a `to_json`, a type's own `empty()` that `omit_empty` asks, the `describe()` of a type described
object by object, a view's getter over a value of any kind): the writing keeps the way to it, the container and the
index and each member below its parent, finds it again after each such call, and writes the rest of the element from
where it then lies. A getter that grows the container has the rest written from the element's new place; one that erases
or inserts before it, from the element the container holds at that index then; where the index is past the count, or an
optional or a variant the element lay in no longer holds it, the element being written is gone and the writing throws
`std::logic_error`; a vector a callback shrinks ahead of the element being written is written to its new end, and the
elements a callback adds past the count the container had when its writing began are not written. A record whose members
are numbers, booleans, strings, enums and json values alone, read in place with no view of the call for their types,
finds nothing again, and a vector, a deque or a fixed array of such records keeps no way to its elements and reads its
count once; a member of any other kind (a container, a pointer, a record, a text type of the program's) or a getter
makes the record find its place again after it, and its container after each element. A getter that is a function and
gives a value whose writing runs the program's code (a record, a container, a value under a view) has that value written
from a copy the writing holds, a copy of the value made at each call: the program's code below it that moves the object
moves nothing the writing reads. Another thread that changes the value under the writing breaks it, as it breaks the
containers' own iteration. Two cases the writing cannot find its place again in, and does not catch: a getter of the value of a
map that is not held (a map of the program's own, a flat map, a map whose keys have a JSON of their own), that erases
that element itself (the container's iteration does not keep the element it stands on), and a getter that is a function returning a reference
into its object, of a value that cannot be copied, when the program's code below it moves the object (a reference cannot
be told from a value, and such a value cannot be held as a copy). Each reads a destroyed element. They hold until core's
iteration and its getters give the writing a way to find such an element again (DESIGN 1510); until then a program's
getter must not do either. Nor does the writing catch a container of the program's own (a sequence, a set or a map)
whose `begin()` or `end()` moves
or destroys what the writing stands in (grows the vector it lies in): it goes on inside the destroyed container, and the
behaviour is undefined (DESIGN 1624).

## Exceptions

- `length_error` when the text would pass the 4 GiB a [string](../../core/string/README.md) holds; the text is
  measured where its block grows, and the writing stops as soon as it would pass.
- `logic_error` when the program's code the writing calls (a getter, a value form, a `to_text`, a `to_json`, a type's
  own `empty()`) takes away the element of a vector or a deque being written, empties the optional or changes the
  variant it lay in, or moves a container being written by its own iteration that is not one of the library's own (a
  hash container, a container of the program's own or a class derived from one of the library's that is not held, a
  `range` over an iterator, a generator, a concurrent or a weak container), moves by a copy a map or a hashed set
  written holding its nodes with entries of it still to write, or erases the entry or element being written of such a
  map, set or list, its last read included (How it works, above).
- What the program's code that the writing calls throws: `describe`, a field's `to_text` or `to_json`.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <cmath>

using namespace sgcl;

struct point {
    double x = 0;
    double y = 0;

    void describe(field_list& f) {
        f.add("x", x);
        f.add("y", y);
    }
};

int main() {
    println(encoding::json::stringify(point{1, 2.5}).value());
    println(encoding::json::stringify(point{1, 2.5}, encoding::json::pretty).value());

    map<string, int> scores = {{"go", 3}, {"cpp", 5}, {"rust", 4}};
    println(encoding::json::stringify(scores).value());
    println(encoding::json::stringify(vector<float>{0.1f, 1.5f}).value());

    auto wrong = encoding::json::stringify(point{NAN, 0});
    println(wrong.error().message());
}
```

Output:

```text
{"x":1,"y":2.5}
{
  "x": 1,
  "y": 2.5
}
{"cpp":5,"go":3,"rust":4}
[0.1,1.5]
/x: NaN is not a JSON number
```

A public view, which hides a field of every `user` the value reaches:

```cpp
#include <sgcl/core.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

struct user {
    int64_t id = 0;
    string name;
    string password_hash;
    tracked_ptr<user> manager;

    void describe(field_list& f) {
        f.add("id", id);
        f.add("name", name);
        f.add("password_hash", password_hash);
        f.add("manager", manager);
    }
};

int main() {
    auto public_view = mapper_view<user>({
        {"id", &user::id},
        {"name", &user::name},
        {"boss", [](const user& u) { return u.manager ? u.manager->name : string("-"); }},
    });
    user u{2, "Ala", "x", make_tracked<user>(user{1, "Ola", "y", nullptr})};
    println(encoding::json::stringify(u, public_view).value());
    vector<user> team = {u, *u.manager};
    println(encoding::json::stringify(team, public_view).value());
}
```

Output:

```text
{"id":2,"name":"Ala","boss":"Ola"}
[{"id":2,"name":"Ala","boss":"Ola"},{"id":1,"name":"Ola","boss":"-"}]
```

A pair through a view of two named entries, the object of them, and the same pair through a mapper whose entries
only set, the pair's own array:

```cpp
#include <sgcl/core.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

using interval = pair<int, int>;

int main() {
    const mapper_view<interval> named({{"from", &interval::first}, {"to", &interval::second}});
    const mapper<interval> setters({{"from", &interval::first}, {"to", &interval::second}});
    println(encoding::json::stringify(interval{3, 7}, named).value());
    println(encoding::json::stringify(interval{3, 7}, setters).value());
}
```

Output:

```text
{"from":3,"to":7}
[3,7]
```

## See also

- [parse](parse.md): the way back, `parse<T>`
- [save](save.md): the text into a file
- [from](from.md): the value of a program's type as a json
- [to_string](to_string.md): the text of a json
- [mapper_view](../../core/mapper_view/README.md): a view of a type, given to a call
- [sgcl::encoding::json](README.md)
