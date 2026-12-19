[sgcl](../README.md) › [encoding](README.md)

# sgcl::encoding::diff_fields\<T\>

```cpp
template<class T>
vector<field_change> diff_fields(const T& before, const T& after);                                // (1)
template<class V, class T>
vector<field_change> diff_fields(const V& before, const V& after, const mapper_view<T>& view);    // (2)
```

What changed between two values of a [described](../core/field_list/README.md) type, each change by its path, a JSON
Pointer (RFC 6901) of the fields' names, the elements' indexes and the keys (`/manager/age`, `/tags/2`; a `~` in a name
or a key is `~0`, a `/` is `~1`; the value itself is the empty text), with the two values as
[debug_string](debug_string.md) writes them: a
field changed, an element or a key added or taken out (`(none)` on the side that has not it). Records are compared field
by field, sequences index by index, maps key by key, through pointers; the same object, or a pair of objects compared
already (a cycle), has no change. The result is empty exactly when the values are equal, as [deep_equal](deep_equal.md)
has it, and one input gives the same changes at the same paths, whatever the addresses of its objects; a text that
writes a set whose hash is taken from addresses (a set of pointers) has its elements, and its marks with them, in the
order those give.

An object of one value may meet many of the other's, and is gone through with each, up to a bound. The size of an object
is one for itself and one for each field, each element and key of its containers and each character of its texts and
keys, without the objects its pointers lead to. Two objects of which one was gone through before, with another partner,
are gone through field by field while the sizes of all objects so met again come to at most 65536 more than those of the
objects gone through. A pair that would take them past that is, where its objects are not equal, one change at its own
path, with its two texts as every other: the program is told where the values differ, not which fields of that pair do.

A path is whole while it has at most 256 characters, or while the longer ones of the result come to at most 1 MiB. A
longer one after that begins at the change before it where that is shorter: `#(change 12, 2 up)#/next/v` is the path of
the result's change 12, counted from 0, without its last two steps, then `/next/v`; without `, 2 up`, the whole of that
path. One that shares with the path before it no more characters than such a beginning has is whole all the same. Such a
text is no JSON Pointer, which is empty or begins with `/`, and [json::at_path](json/at_path.md) refuses it.

Each text reads by itself: it is `debug_string`'s of the value under the same view, an object a pointer reaches more
than once in it marked `#1=` where it is first written and `#1#` after, the numbers of each text its own, from 1; two
types at one address (an object and its base, or its first member) are two objects to a text, each with its mark, and
to the comparison. So an object that many changes reach is written whole in each of them, up to a bound on what one call writes again: the
characters of objects an earlier change of the same side (`before`, or `after`) wrote already, each counted without the
objects inside it, are free while they are at most 65536 more than the characters that side wrote a first time. From
the text that would go past it on, an object an earlier change wrote is written as a reference to that change,
`#(/users/0)#`, its contents in that change's text of the same side; where that change's path is longer than 128
characters, by its index in the result, `#(change 12)#`. The reference names the change, not the place in its text: an
object inside a large value is one of those that text writes. A later text is whole again once enough was written a
first time since. An object that a getter, a value form or a range makes anew at each call is one object to the texts,
the one its place gave them from the second text on that meets such an object (the first one's own are others). A
string, a number and a container by value are no objects: one that many objects hold is written in the change of each. A
text of the program's that looks like a mark or a reference stands in its quotes.

Values of any depth are compared on a thread of any stack: records, pointers, vectors,
deques and fixed arrays on a stack of the walk's own on the heap, both values' elements by index, a list's and a map's
elements of `before` by calls (by core's checked walk where reading them may run the program's code, by core's own walk
where the types' tables show none can), while the thread's stack lasts, and past it by places kept on that stack (a
pointer element by its object, held).
It keeps both values' elements at any depth where a container gives them at no place of their own (a range of the
program's own whose iterator gives them by value; a container whose elements a value form reads, (2) below) or where a
walk in order would give copies that end with it: a map of the program's own without `find`, whose values hold more than
numbers and texts and are no pointers, is kept by the places of its entries, where its iterator gives them in the map.
Where it keeps places (`after`'s list, both values' past the thread's stack and in those containers, and the sets of
both as [deep_equal](deep_equal.md) keeps them), a range of the program's own whose
iterator gives its elements by value (a temporary at each step, gone when the step ends) is kept as copies core makes
of its elements by their copy constructor, held to the end of the call: a copy an element and one block a range;
one whose elements cannot be copied ends the call there with `std::logic_error` (DESIGN 1624).
Nor has an element a place to keep in a map of the program's own whose iterator gives its entries by value, or in any
container of the program's own whose iterator gives a reference to what it holds itself
([field_list](../core/field_list/README.md#rules) says what its references may lead to).
There a pointer is kept by its object, and a number, a text, an enum, or an
optional, a pair, an array or a vector of them by a copy; anything else (a record) is read while the container's own
walk stands at it, and where the walk would have to keep it, the call ends with `std::logic_error`: in `after`'s list
or map with `find`, and in both values' past the thread's stack (`after`'s map without `find` is read, inside
`before`'s walk, from the copies core makes of its entries in its keys' order).
Every object a pointer of either value leads to is held from where the walk first
meets it to the end of the call, so a getter, a value form or a `to_json` that lets go of one never leaves the walk
reading it. What it does not catch: (a value form's elements aside: (2) below) an element by value of `after`'s list or map, which is found by its kept place, and
of `before`'s past what the thread's stack walks by calls and in such a map without `find`, kept by its place, is read
from an erased place if the program's code or another
thread erases it while the call runs (`before`'s map walked in its keys' order by calls keeps each entry across the
program's code where its kind allows, whatever its keys: a node of the library's map held and an entry erased meanwhile,
or put back from its node handle under another key, passed over but in the two cases below, an immutable map's version
held, a map of std or of the program found again by its key, an entry erased meanwhile passed over, or copied, and one
that allows neither refused, Exceptions; where its keys' texts are a type's own, the test of the open values runs after
each key's text and after each `find` of the program's, before the map is touched again, so a key's `to_text` that
destroys the map's holder throws as above); a program whose code or other threads change such a container while it is
compared compares a snapshot. Nor does such a walk pass over an entry put back from its node handle under another key in
two cases, though nothing freed is read: where the map's keys are a type's own text, the entry is given under the text
its key had when the walk began, a key the map no longer holds; where they are strings, it is given under its new key,
at the old key's place in the order, when the new key has the old one's length and its characters lie where the old ones
lay. That is every re-keying of a `std::string` key short enough to keep its characters inside itself (up to 22
characters in libc++) to another of the same length, every key copied into the old one's storage with the same length
(`nh.key() = k`), and, rarely, new characters made where old ones already freed lay. A list's, a set's or a map's
element other than the one the walk is reading, which the program's code erases or adds while the walk is in that
container (its getter, its own `to_text` or `to_json`, a map key's text) is passed over, never read, or not given by the
walk under way: core's checked walk holds each node of a container of the library's for the walk and gives an element
only while its node is still in the container. The one it is reading is open while the walk reads it by calls, by the node core's checked walk gives it with (a
concurrent container's aside: another thread erasing its element is ordinary use of it): the program's code that erases
it, its last field's getter included, throws `std::logic_error` before another of its parts is read, as for a vector's
element. A node container of std's (a list, a forward_list, a set, a map and
their multi and unordered kinds), under any order, hash, equality or allocator, whose elements a view's value form reads
(a view over their type, or over a type inside an optional, a pair, a tuple, an array or a vector of them, looked for
through the first element, at most 8 levels and 64 parts deep, copying past that) is never read on std's own iteration,
which holds nothing. A list's and a forward_list's elements of `before`, and a set's of either value (a set that changed
is written whole), are copied first, element by element, by core's walk, which runs none of the program's code, and the
value form reads the copies: what the container held when the walk began is given, an element the program's code erases
meanwhile still is, one it adds is not (a set's comparison and its text are two walks: the text gives what the set holds
when it is written). A map of std's of `before` is copied first the same way, its keys' texts end to
end beside its values (a key's text of the program's run on a copy of the key), and given in the order of its keys'
texts (package 1576; core's walk finding each entry again by its key before): an entry the program's code erases
meanwhile still is given, one it adds is not. A copy is given through one element or value filled again for
the next, so a getter must not keep the address of its argument past its return. [debug_string](debug_string.md),
[json::stringify](json/stringify.md) and [cbor::encode](cbor/encode.md) take the same decision and the same copies. A
[range](../core/range/README.md) of the library's iterates by the iterators it was made from, which may be the
program's code, so it is walked as a range of the program's own, under a view too, and not copied first as a list of
std's is; one over a single-pass iterator does not compile
([field_list](../core/field_list/README.md#rules)). Where the tables show that reading a container's
elements runs none of the program's code (the library's scalars and strings, a record read by a table made once with no
getter, setter or value form, and the library's own containers of such under any hash, equality and order, which no read of them
runs),
core's own walk holds nothing: nothing of the program runs there to change the container. Nor does it catch an element
of a container type the program writes itself (its `begin()`, its `size()` and its iterator its code) that its own code
erases while the walk stands on it: such a container is walked on its own iteration, whose rule that erase breaks, and
the walk cannot see it. That holds while core keeps no node of such a container's elements; lifting it takes a form that
finds each entry of such a map with `find` again by its key in the map's own order (its cost unmeasured), and for any
other such container nothing cheaper than a search of the whole container after each call of the program's code.
A sequence or a set of the program's own walked by its iteration has its `begin()` and its `end()` each followed
by the walk's test of its open values before the container or an element is touched again (DESIGN 1624), so that a
`begin()` that moves or destroys the container itself (grows the vector it lies in) is found as a getter's change is,
before its `end()` runs on it. A map of the program's own has the test after its `begin()`, its `end()` and, in key
order, its `size()`, its `find` and a key of its own type made or copied, before the map or an entry is touched again
(DESIGN 1650). Not caught: an operation of the iterator itself (a dereference, a step, a comparison, the end of its
life) that moves or destroys the sequence, the set or the map it goes over, or what holds it: as with the iterators of
std, that is the program's defect, and the behaviour is undefined (DESIGN 1651). Nor does it count as the program's code
the `size()` and the access by index of such a container that is random-access: core reaches it by index as it reaches a
vector, so a change that code makes is seen only by the test the next call of the program's code brings; lifting it
takes core's operations telling the walk that a container's own operations are the program's.

An element of a vector, a deque or a fixed array, an optional's value and a variant's alternative (of either value) are
open while the walk compares them by value. A leaf of a type's own `to_text` or `to_json` is open so too, both values'
leaves of a pair at once, and an element of one value alone while its text is written: the code of one value's leaf that
moves what holds the other value's leaf, or its own (the optionals and variants it lies in and the element of a vector,
a deque or a fixed array that holds them), throws before that leaf is read, its comparison's or its text's, at any
depth. Each time the program's code has run (a getter, a value form, a type's own `to_text` or `to_json`, a type's
`describe`), the walk reads again, before it goes on, where each open value lies and how many elements its container
holds, and a change throws `std::logic_error`: an open element moved, shifted or erased, its container's count changed
while it is open, an optional reset, a variant switched. The walk never reads the moved element again and never goes on
from another element's fields. An element erased or added while no element of its container is open (by code that runs
after the open element's last read, or outside the container) throws nothing: the walk reads the count again and stops
at it or walks the new elements; nor does a [concurrent](../concurrent/README.md) container that another thread changes
(its elements are never open by value) or an immutable one. What the test does not see: an erase and an insert that
leave the count and the open element's place as they were (the rest of the open element is then read from the one now
there), and a change by the program's code, deeper than 16 open values under one object (8 levels of containers here,
where each level opens an element of both values; an optional's value and a variant's alternative open one each, a leaf
of a type's own `to_text` or `to_json` included), to an open value that is neither among the 16 nearest the object a
pointer led to, or the value, nor among the 4 newest (the pair the walk compares and the pair that holds it) nor, past
them, among the values down to the nearest element pair of a vector, a deque or a fixed array (the optionals and
variants of both values between them, at most 16 more), an open element of a list, a set or a map, whose node is read where it lies among these values, counted in none
of these bounds: a change made in place there (an element added inside its
container's buffer, the elements after the open one erased) is read on from that value's old place while the walk is
deeper, and the test reads it again once the walk closes back to it, an object a pointer leads to in between included; a
holder there that the program's code destroys (the open element or one before it erased, its container emptied or moved
to a new buffer, an optional reset, a variant switched) leaves the newest values inside destroyed objects, the next test
reads through them, and the behaviour is undefined (the process may end): what lifts it is a change of core (an element
handed out with its owner), not a longer test. The newest and the values down to the element pair are read again at
every depth, so a change to what holds the leaf the walk reads next (the optionals and variants it lies in and the
element of a vector, a deque or a fixed array that holds them), of either value, throws at any depth; a leaf with more
than 16 optionals and variants between it and that element (a chain only a map's, a list's or a set's values lead
through) has the rest of them read as the deeper values are.

1. By the default views of the types.
2. Every `T` the values reach through `view` ([mapper_view](../core/mapper_view/README.md)): its readable entries, a
   computed one by its getter, a `T` whose view has no named entries by its value form; every other type by its own
   default view. A change of what the view leaves out is no change.
   An entry's own view holds over its value down to the first pointer: the object a pointer leads to is one object
   however it is reached, compared under `view` alone.
   A value form stands over a value of any type, a number or a text too, wherever the walk meets it: alone, in an
   optional, as an element of a container, as a map's value (never a map's key); what it gives, a number, a record,
   a list or an object a pointer leads to, is compared in its place. The same object given twice is one object, so
   a form that leads back to an object of the walk ends there, as a cycle does; a form that makes a new object at
   each call, with a `T` in it, gives a graph without end, and the walk does not return. A set, a pair and a tuple
   are compared whole and, where they differ, written whole. The getters and the value forms under a value written run
   once to count the objects its marks need and once more for its text (a number's and a text's once), after the
   comparison's one; where a text turns to references, the count begins anew. An object made anew at each call would
   hide the ones met again, so what may lead to an object is asked for a limited number of times at a place. In what is
   gone through again, an object met with another partner and all below it, what a getter, a value form or a range that
   makes its elements gives is kept, from the first that gave a value with a pointer in it on, and given again at the
   same place (at equal elements that a container of the program's own keeps at one place it is one object, which a text
   writes once and marks); and so it is for the texts from the second on that asks for such a value. Such a getter so runs at a
   place once where its object is gone through the first time, as `before`'s and as `after`'s, and once more where it is
   kept, and for the texts twice in the first of them and once more after; one that gives a value without pointers, each
   time its object is gone through. The getters of an object run once more for its size, where that is asked for, unless
   they give a number or a pointer; one that throws there ends the call as it does anywhere. What is not bounded so:
   a range of the program's own that gives its elements by reference and makes their objects anew at each iteration,
   whose objects are new ones each time it is walked; and a getter or a value form that makes its object anew, asked at
   a value that lies in no place of its own (a record in a map whose iterator gives its entries by value, above): nothing
   is kept there, and it is asked each time.
   The code of a value form may erase the elements of the container the form reads one of. Besides the copies named
   above, where the walk keeps the places of elements (`after`'s list or map, and both values' past the thread's
   stack) it keeps copies instead of those a value form reads (numbers, texts, enums, and optionals, pairs, tuples,
   arrays and vectors of them, in a container of the library's or std's): they are given as they stood when they
   were copied. An element of a vector, a deque or a fixed array is read by its index, and a change of it throws
   `std::logic_error` (below, Exceptions).

## Parameters

| Parameter | Description |
|---|---|
| `before`, `after` | the two values |
| `view` | (2) the view the `T`s are compared through |

## Return value

The changes, a [field_change](field_change.md) each, in the order of the fields; none when the values are the same.

## Complexity

Let n be the size of the two values, each object counted once: the fields, elements, keys and characters, and the
objects. Field by field the call goes through at most 2 * n + 65536 of them, whatever leads to what, and gives at most
as many changes: the size of an object met again is asked for before it is gone through. What a getter, a value form or
a range gives counts at every place it stands at, once, and once more where the object that holds the place is gone
through again (above): at most twice. An object's size is read once, and only of objects met again, or of all gone
through where the sum comes to 65536; there, or where the pairs come to more than three for each object (first asked at
256), the objects are parted into classes, which reads each once more, and pairs of equal objects are passed over. The
paths of the changes come to at most 1 MiB, 256 characters and a reference of some 40 a change, and once the steps of
the walk. The texts of each side come to what its objects are written in once, those of the first text that asks a
getter for one counted apart from the others', as much again and 65536 characters, and one text past that; and in each
change to what it holds by value.

What a set, a pair or a tuple holds is compared whole, as [deep_equal](deep_equal.md) does it, with its bounds for the
whole call, and so is a pair of objects past the bound above, by the classes.

It holds, until it returns, a word for each object of either value, in a vector that doubles past the first 16; for each
pair of objects gone through 24 bytes in such a vector and at most 43 in a hash table, the first 12 in the call's own
frame; from the
first object met again on, 16 bytes more a pair gone through and at most 64 in a hash table for each pair of objects both
met before; for each object written another word, 24 bytes and a slot of a hash table of 4 bytes at most three quarters
full; a call that parts the objects, what `deep_equal` takes for it; and for each value of a getter or a value form that
is kept (above) what it takes for one. A container of std's copied first for a
view's value form (above) takes, for numbers, bools, enums and strings, memory of the call, freed when it returns (8
bytes an element, and a string's characters in one buffer that grows by doubling, at most twice what it holds), and for
other elements a block of their size and count, whose memory the collector takes back at its next cycle, what each copy
owns given back when the walk returns. A map of std's whose composite value a view's value form reads keeps one value of
its type for the walk. Where the walk keeps copies of elements a value form reads, they are one block of their count and
size a container, held until the call returns, when what each copy owns is given back.

## Exceptions

- What the description throws.
- `std::logic_error` when the program's code changes a container while the walk has one of its elements open, an
  optional or a variant while the walk reads its value (above).
- `std::logic_error` where the walk keeps the elements of a container of the program's own whose iterator gives
  no place in it, and they cannot be copied (above).
- `std::logic_error` for a map of the program's own type, `before`'s, walked in its keys' order by calls, that has no
  `find` and whose key or value cannot be copied, whatever its keys (strings, integers, booleans, a type's own text): no
  way of walking it in that order keeps its entries alive while the program's code runs, so the walk is refused before
  any of its entries or keys' texts is read (the message names the type and `find`). Giving the type a `find` by key, or
  entries that can be copied, lets it be walked. Past what the thread's stack walks by calls such a map is walked by the
  places of its own entries, kept as every place past it is, where its iterator gives them in the map (above).
- `std::logic_error` when the program's code changes the values while the call compares objects it has parted into
  classes, as [deep_equal](deep_equal.md) has it.
- `std::length_error` where more than 2^32 - 2 objects, or pointers in them, are to be parted into classes.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

struct user {
    string name;
    int age = 0;
    tracked_ptr<user> manager;

    void describe(field_list& f) {
        f.add("name", name).length(1, 40);
        f.add("age", age).min(0).max(150);
        f.add("manager", manager);
    }
};

int main() {
    user a{"Ala", 30, make_tracked<user>(user{"Ola", 50, {}})};
    user b = encoding::clone(a);
    b.age = 31;
    b.manager->name = "Ela";
    for (const auto& c : encoding::diff_fields(a, b)) {
        println("{}: {} -> {}", c.path, c.before, c.after);
    }
}
```

Output:

```text
/age: 30 -> 31
/manager/name: "Ola" -> "Ela"
```

A key with a `/` in it, and one object before against two after: each pair is gone through, far below the bound.

```cpp
#include <sgcl/core.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

struct route {
    int hops = 0;
    vector<string> tags;

    void describe(field_list& f) {
        f.add("hops", hops);
        f.add("tags", tags);
    }
};

int main() {
    tracked_ptr any = make_tracked<route>(route{1, {"net"}});
    map<string, tracked_ptr<route>> before;
    map<string, tracked_ptr<route>> after;
    for (string key : {"10.0.0.0/8", "lan~1"}) {
        before.insert_or_assign(key, any);
        after.insert_or_assign(key, make_tracked<route>(route{int(key.size()), {"net"}}));
    }
    for (const auto& c : encoding::diff_fields(before, after)) {
        println("{}: {} -> {}", c.path, c.before, c.after);
    }
    println("[{}]", encoding::diff_fields(1, 2)[0].path);   // the value itself
}
```

Output:

```text
/10.0.0.0~18/hops: 1 -> 10
/lan~01/hops: 1 -> 5
[]
```

An object that changes share, whole in each text with the marks of that text, and by a reference once the texts have
written 65536 characters of it again:

```cpp
#include <sgcl/core.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

struct team {
    string name;
    tracked_ptr<team> parent;
    tracked_ptr<team> partner;

    void describe(field_list& f) {
        f.add("name", name);
        f.add("parent", parent);
        f.add("partner", partner);
    }
};

int main() {
    tracked_ptr board = make_tracked<team>(team{"board", {}, {}});
    vector<tracked_ptr<team>> none;
    vector<tracked_ptr<team>> teams{make_tracked<team>(team{"sales", board, board}),
                                    make_tracked<team>(team{"press", board, {}})};
    for (const auto& c : encoding::diff_fields(none, teams)) {
        println("{}: {}", c.path, c.after);
    }
    board->name = string(std::string(40'000, 'b'));   // a long text in the shared object
    for (int i = 0; i < 4; ++i) {
        teams.push_back(make_tracked<team>(team{"new", board, {}}));
    }
    println("{}", encoding::diff_fields(none, teams).back().after);
}
```

Output:

```text
/0: {name: "sales", parent: #1={name: "board", parent: null, partner: null}, partner: #1#}
/1: {name: "press", parent: {name: "board", parent: null, partner: null}, partner: null}
{name: "new", parent: #(/0)#, partner: null}
```

## See also

- [field_change](field_change.md)
- [deep_equal](deep_equal.md)
- [field_list](../core/field_list/README.md): the description the tools read
- [sgcl::encoding](README.md)
