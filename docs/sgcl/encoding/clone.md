[sgcl](../README.md) › [encoding](README.md)

# sgcl::encoding::clone\<T\>

```cpp
template<class T>
T clone(const T& value);                        // (1)
template<class V, class T>
V clone(const V& value, const mapper<T>& m);    // (2)
```

A deep copy of a value of a [described](../core/field_list/README.md) type: every object a pointer reaches made anew, where a
copy of the value would share them, with the graph's shape kept — an object reached twice is one object in the copy
reached twice, and a cycle is a cycle. Pointers of two types to one address (to an object and to its base, or to its
first member) share one object in the copy too where the pointer of the object's own type, the one it was made as, is met
first. Where another is met first it is copied as what it points to, a base's pointer as the base alone, and each type
then has a copy of its own. The unknown fields a type [keeps](../core/field_list/keep_unknown.md) are copied too.

1. By the default views of the types.
2. Every `T` copied through a [mapper](../core/mapper/README.md) of `T`: each entry it both reads and writes, read by
   its getter and given to its setter; what it does not read or write keeps the value a default `T` has.
   An entry's own mapper holds over its value down to the first pointer: the object a pointer leads to is copied
   once however it is reached, under `m` alone. A setter that is no member gets a value made apart, filled, then
   moved to it.

An object a pointer leads to is made where the pointer is and filled after, from a list, not inside the copy of the
value that holds it. A value of any depth is copied on a thread of any stack: records, pointers, vectors, deques and
fixed arrays on a stack of the copy's own on the heap, a vector's, a deque's and a fixed array's elements by index, a
list's, a set's and a map's elements each by a call (by core's checked walk where reading or copying them may run the
program's code, by core's own walk where the types' tables show none can: an element that is one of the library's
scalars or strings, or a record of them read by a table made once with no getter, setter or value form, in the library's
own container under any hash, equality and order, which no read of it runs; such a copy runs no constructor or destructor of the program's
types inside the walk, the copy's elements made before it and moved in after it), while the thread's stack lasts, and
past it by places kept on that stack (a pointer element by its object, held).
Where it keeps places (a list of leaves read whole before its copy is filled, and past the thread's stack), a range of
the program's own whose iterator gives its elements by value (a temporary at each step, gone when the step ends) is
kept as copies core makes of its elements by their copy constructor, held to the end of the call: a copy an element and one block a range;
one whose elements cannot be copied ends the call there with `std::logic_error` (DESIGN 1624).
Nor has an element a place to keep in a map of the program's own whose iterator gives its entries by value, or in any
container of the program's own whose iterator gives a reference to what it holds itself
([field_list](../core/field_list/README.md#rules) says what its references may lead to).
There a pointer is kept by its object, and a number, a text, an enum, or an
optional, a pair, an array or a vector of them by a copy; anything else (a record) is read while the container's own
walk stands at it, and where the walk would have to keep it, past the thread's stack, the call ends with
`std::logic_error`.
Every object of the value a pointer leads
to is held from where the copy first meets it to the end of the call, so a getter, a value form or a `to_json` that lets
go of one never leaves the copy reading it.

The copy of a container is made with as many elements as its source holds when its copy begins: a vector's, a deque's
and a list's made by default and filled where they lie; the elements of a set, of an immutable or a concurrent container
and of any container of the program's own, and a map's values, made first in a block of their own, filled there, then
moved in (a map's values under the keys their texts read as, as a read of the map puts them: of two keys of one text,
the later). An element of a vector, a deque or a fixed array, an optional's value and a variant's alternative are open
while they are copied, in the source and, where the copy is filled in place, in the copy; so is a list's, a set's and a
map's element of the library's that core's checked walk gives, by the node it holds the element by (a concurrent
container's elements aside: another thread erasing one is ordinary use of it, and its walk passes over one erased). Each
time the program's code has run (a getter, a setter, a value form, a type's own `to_text` or `to_json`, a type's
`describe`, a map key's text and the key made again from it with its `from_text` as the copy's map is filled, a set's
comparison of the program's type as its copy takes the elements), the copy reads again, before it goes on, where each
open value lies and how many elements its container holds, and a change throws `std::logic_error`: an open element
moved, shifted or erased, its container's count changed while it is open, an optional reset, a variant switched, an open
element of a list, a set or a map erased (its last field's getter erasing it included, as for a vector's element). The
copy never reads the moved element again and never goes on from another element's fields. An element erased while no
element of its container is open throws too where the container is read by index (a vector, a deque, a random-access one
of the program's own), before its next element, an element added too; and where it is a list, or a sequence of the
program's own that gives references and whose `clear` and `push_back` return nothing, when its walk gives fewer elements
than it held at the beginning (the copy of any other sequence of the program's own holds what the walk gave). A list, a
set and a map of the library's whose elements may run the program's code are walked by core's checked walk, each node
held for the walk: an element other than the one being copied that is erased meanwhile is passed over, one added is not
given, so a list's copy after a growth and a sorted set's or a sorted map's copy hold the elements the container held
when the walk began and still held when reached. A concurrent container takes what its own iteration gave: an element
erased ahead of the iteration passed over, one added behind it not seen. A hashed set or map of the library's is walked
as a sorted one, its nodes held before the program's code runs, so a growth that relinks its table passes over nothing
that stood in it: its copy holds the elements it held when the walk began and still held when reached. A concurrent
hashed set or map, walked by its own iteration, which such a growth may make pass over elements, has its count read
again after the walk, and its copy holds what the walk gave only when the count is no larger, as has a hashed container
of `std`'s or of the program's. An immutable container's iteration walks the version it began with to its end, so its
copy holds that version whole.

A container that gives more elements than its copy was made for throws `std::logic_error("clone: a container grew while
it was copied")`: a concurrent container's or a program's own container's iteration that gives an element added ahead of
it, a hashed container other than the library's own that holds more after its walk than it gave, and a [concurrent](../concurrent/README.md)
container to which another thread adds while it is copied, which is ordinary use of it. The block a copy is made in
holds the count its source had, and core gives no way to grow it, so clone throws where the iteration would add; when
core's container operations let a block grow (or a second pass take what the first missed), such a container is copied
as its iteration gives it, an element added ahead seen. Until then a program copies a concurrent container that other
threads change as a snapshot of its own, under its own lock or from a copy.

A value of a type with its own `to_text` or `to_json` is copied through it and the type's `from_text` or `from_json`,
whose result is assigned into the copy's place straight after it, with no test between them: such a function that
empties, moves or frees what holds that place in the copy (through state the program keeps) has its result assigned to
a place that is gone, so it must not do it (DESIGN 1511).

What it does not catch: an element by value of a list, a set or a map past what the thread's stack copies by calls,
which is found by its kept place, is read from an erased place if the program's code or another thread erases it while
the call runs; so is an element of a list in the copy (its place kept while the copy's elements are filled) that a
setter of an object of the copy erases. Nor does it catch an element of a container type the program writes itself (its
`begin()`, its `size()` and its iterator its code) that its own code erases while the walk stands on it: such a
container is walked on its own iteration, whose rule that erase breaks, and the walk cannot see it. That holds while
core keeps no node of such a container's elements; lifting it takes a form that finds each entry of such a map with
`find` again by its key in the map's own order (its cost unmeasured), and for any other such container nothing cheaper
than a search of the whole container after each call of the program's code.
A sequence or a set of the program's own walked by its iteration has its `begin()` and its `end()` each followed
by the walk's test of its open values before the container or an element is touched again (DESIGN 1624), so that a
`begin()` that moves or destroys the container itself (grows the vector it lies in) is found as a getter's change is,
before its `end()` runs on it. A map of the program's own has the test after its `begin()`, its `end()` and, in key
order, its `size()`, its `find` and a key of its own type made or copied, before the map or an entry is touched again
(DESIGN 1650). Not caught: an operation of the iterator itself (a dereference, a step, a comparison, the end of its
life) that moves or destroys the sequence, the set or the map it goes over, or what holds it: as with the iterators of
std, that is the program's defect, and the behaviour is undefined (DESIGN 1651). Nor does it count as the program's code
the `size()` and the access by index of such a container that is random-access: core reaches it by index as it reaches a
vector, so a change that code makes is seen only by the test the next call of the program's code brings. Nor does it
count the constructors, the move constructors and the destructors of the program's types that core runs where it makes,
moves or replaces a value (an element emplaced or staged, the default elements a copy is made with, an optional's or a
variant's making of a value and the destruction of the one it replaces, the value a setter is given, the moves inside a
container's taking of its elements and the moved-from values then destroyed); of these it counts only the destruction of
a map's old keys when the map's copy is put in place. A change of a container being copied that one of them makes is
seen only by the test the next counted call of the program's code brings, or by the count a container's copy reads at
its end; until then the copy reads on from the places it had, which such a change may have destroyed, until core's value
operations tell clone that a type's construction or destruction runs the program's code (DESIGN 1510). What the test
does not see: an erase and an insert that leave the count and the open element's place as they were (the rest of the
open element is then read from the one now there), and a change by the program's code, deeper than 16 open values under
one object (8 levels of vectors or deques filled in place, where each level opens the source's element and the copy's;
an optional's value and a variant's alternative open two, the source's and the copy's), to an open value that is neither
among the 16 nearest the object a pointer led to, or the value, nor among the 4 newest nor, past them, among the values
down to the nearest element of a vector, a deque or a fixed array (at most 16 more), an open element of a list, a set or
a map, whose node is read where it lies among these values, counted in none of these bounds: a change made in place
there is read on from that value's old place while the copy is deeper, and the test reads it again once the copy closes
back to it; a holder there that the program's code destroys (the open element or one before it erased, its container
emptied or moved to a new buffer, an optional reset, a variant switched) leaves the newest values inside destroyed
objects, the next test reads through them, and the behaviour is undefined (the process may end): what lifts it is a
change of core (an element handed out with its owner), not a longer test.

A set orders or hashes an element as it takes it, which may look at the objects its pointers lead to: every object its
elements reach is filled before it takes them, those made earlier and still waiting too, so its order or hash never sees
an object empty, but for a cycle back into an object still being copied, which is filled only after the set that reaches
it.

## How it works

The copy walks the value once, its own stack of frames on the heap, each object once: a hashed map of the copies made,
keyed by their originals' addresses, holds an entry of four words for each object until the call returns, and a list of
the objects made and not yet filled three words for each while it waits. A container's copy is made before its elements
are copied: the default elements of a vector, a deque or a list, or the block of a set, a map, an immutable or a
concurrent container or of one of the program's own, whose elements are moved in once each; while its elements are
copied, a list keeps a word for each element of its copy, a map the texts of its keys, and a container past the thread's
stack two words for each element of its source. The test of the open values allocates nothing: they are a window of at
most 36 values on the copy's own record, and each call of the program's code is followed by one read of them and of the
counts of their containers. Elements without fields and with no code of the program to run (numbers, strings, pointers
but a set's) are copied straight into the copy's container in one pass over its source.

## Parameters

| Parameter | Description |
|---|---|
| `value` | the value |
| `m` | (2) the mapper the `T`s are copied through |

## Return value

The copy.

## Complexity

Linear in the values under it, each object once.

## Exceptions

- What the description throws, and the construction of `T`.
- (2) `invalid_argument` when a setter refuses the value copied (with its message), or when an entry's getter gives a
  value that cannot be copied, or its setter takes one that cannot be made by default.
- `invalid_argument` when a map key's `from_text` refuses the text its `to_text` gave (with that text).
- `logic_error` when the program's code changes a container while its copy is made, or when a container gives more
  elements than its copy was made for (by the program's code, or by another thread where it is a concurrent
  container), as the description says.
- `logic_error` where the copy keeps the elements of a container of the program's own whose iterator gives no place in
  it, and they cannot be copied (above).

The copy made so far is dropped.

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
    tracked_ptr boss = make_tracked<user>(user{"Ola", 50, {}});
    boss->manager = boss;
    user copy = encoding::clone(user{"Ala", 30, boss});
    println(copy.manager.get() != boss.get());
    println(copy.manager->manager.get() == copy.manager.get());
}
```

Output:

```text
true
true
```

## See also

- [deep_equal](deep_equal.md)
- [field_list](../core/field_list/README.md): the description the tools read
- [sgcl::encoding](README.md)
