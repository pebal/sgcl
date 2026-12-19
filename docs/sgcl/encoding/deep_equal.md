[sgcl](../README.md) › [encoding](README.md)

# sgcl::encoding::deep_equal\<T\>

```cpp
template<class T>
bool deep_equal(const T& a, const T& b);                                // (1)
template<class V, class T>
bool deep_equal(const V& a, const V& b, const mapper_view<T>& view);    // (2)
```

Whether two values of a [described](../core/field_list/README.md) type are the same, field by field, element by element,
through every [tracked_ptr](../core/tracked_ptr/README.md): what Go's `reflect.DeepEqual` is, but over graphs with
cycles, which it may follow without end. Two pointers to the same object are equal without looking; a pair of
objects met again while they are being compared is taken as equal, so a cycle is equal to a cycle of the same values
whatever their sharing. An object is known by its address and its type together: where a pointer to a derived object and
one to its base, or one to an object and one to its first member, lead to one address, each is compared as its type
says, and one's result says nothing of the other's. A set and a map are compared in any order, a NaN is equal to a NaN, and a field's value of a
type with `to_json` or `to_text` is compared by that door.

The objects a pointer leads to are compared after the value that holds it, from a list, not inside its comparison.
Values of any depth are compared on a thread of any stack: records, pointers, vectors, deques and fixed arrays on a
stack of the walk's own on the heap, both values' elements by index, a list's, a set's and a map's elements of `a` by
calls (by core's checked walk where reading them may run the program's code, by core's own walk where the types' tables
show none can), while the thread's stack lasts, and past it by places kept on that stack (a pointer element by its
object, held).
Where it keeps places (`b`'s list or set, both values' past the thread's stack, and `a`'s set of such a range where
reading it may run the program's code), a range of the program's own whose
iterator gives its elements by value (a temporary at each step, gone when the step ends) is kept as copies core makes
of its elements by their copy constructor, held to the end of the call: a copy an element and one block a range;
one whose elements cannot be copied ends the call there with `std::logic_error` (DESIGN 1624).
Nor has an element a place to keep in a map of the program's own whose iterator gives its entries by value, or in any
container of the program's own whose iterator gives a reference to what it holds itself
([field_list](../core/field_list/README.md#rules) says what its references may lead to).
There a pointer is kept by its object, and a number, a text, an enum, or an
optional, a pair, an array or a vector of them by a copy; anything else (a record) is read while the container's own
walk stands at it, and where the walk would have to keep it, the call ends with `std::logic_error`: in `b`'s list, set
or map with `find`, and in both values' past the thread's stack (`b`'s map without `find` is read, inside `a`'s walk,
from the copies core makes of its entries in its keys' order).
Every object a pointer of either value leads to is held from where the walk first meets it to the end of
the call, so a getter, a value form or a `to_json` that lets go of one never leaves the walk reading it. What it does
not catch: (a value form's elements aside: (2) below) an element by value of `b`'s list, set or map, which is found by its kept place, of `a`'s past what the
thread's stack walks by calls, and a value of `b`'s map (found in its keys' order by a sorted pass over places it
keeps), is read from an erased place if the program's code or another thread erases it while the call runs; a program
whose code or other threads change such a container while it is compared compares a snapshot. A list's, a set's or a
map's element other than the one the walk is reading, which the program's code erases or adds while the walk is in that
container (its getter, its own `to_text` or `to_json`, a map key's text) is passed over, never read, or not given by the
walk under way: core's checked walk holds each node of a container of the library's for the walk and gives an element
only while its node is still in the container. The one it is reading is open while the walk reads it by calls, by the node core's checked walk gives it with (a
concurrent container's aside: another thread erasing its element is ordinary use of it): the program's code that erases
it, its last field's getter included, throws `std::logic_error` before another of its parts is read, as for a vector's
element. Where the tables show that reading a container's elements runs none of
the program's code (the library's scalars and strings, a record read by a table made once with no getter, setter or
value form, and the library's own containers of such under any hash, equality and order, which no read of them
runs), core's own walk
holds nothing: nothing of the program runs there to change the container. Nor does it catch an element of a container
type the program writes itself (its `begin()`, its `size()` and its iterator its code) that its own code erases while
the walk stands on it: such a container is walked on its own iteration, whose rule that erase breaks, and the walk
cannot see it. That holds while core keeps no node of such a container's elements; lifting it takes a form that finds
each entry of such a map with `find` again by its key in the map's own order (its cost unmeasured), and for any other
such container nothing cheaper than a search of the whole container after each call of the program's code.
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
leaves of a pair at once: the code of one value's leaf that moves what holds the other value's leaf, or its own (the
optionals and variants it lies in and the element of a vector, a deque or a fixed array that holds them), throws before
that leaf is read, at any depth. Each time the program's code has run (a getter, a value form, a type's own `to_text` or
`to_json`, a type's `describe`), the walk reads again, before it goes on, where each open value lies and how many
elements its container holds, and a change throws `std::logic_error`: an open element moved, shifted or erased, its
container's count changed while it is open, an optional reset, a variant switched. The walk never reads the moved
element again and never goes on from another element's fields. An element erased or added while no element of its
container is open (by code that runs after the open element's last read, or outside the container) throws nothing: the
walk reads the count again and stops at it or walks the new elements; nor does a [concurrent](../concurrent/README.md)
container that another thread changes (its elements are never open by value) or an immutable one. What the test does not
see: an erase and an insert that leave the count and the open element's place as they were (the rest of the open element
is then read from the one now there), and a change by the program's code, deeper than 16 open values under one object (8
levels of containers here, where each level opens an element of both values; an optional's value and a variant's
alternative open one each, a leaf of a type's own `to_text` or `to_json` included), to an open value that is neither
among the 16 nearest the object a pointer led to, or the value, nor among the 4 newest (the pair the walk compares and
the pair that holds it) nor, past them, among the values down to the nearest element pair of a vector, a deque or a
fixed array (the optionals and variants of both values between them, at most 16 more), an open element of a list, a set or a map, whose node is read where it lies among these values, counted in none
of these bounds: a change made in place there (an
element added inside its container's buffer, the elements after the open one erased) is read on from that value's old
place while the walk is deeper, and the test reads it again once the walk closes back to it, an object a pointer leads
to in between included; a holder there that the program's code destroys (the open element or one before it erased, its
container emptied or moved to a new buffer, an optional reset, a variant switched) leaves the newest values inside
destroyed objects, the next test reads through them, and the behaviour is undefined (the process may end): what lifts it
is a change of core (an element handed out with its owner), not a longer test. The newest and the values down to the
element pair are read again at every depth, so a change to what holds the leaf the walk reads next (the optionals and
variants it lies in and the element of a vector, a deque or a fixed array that holds them), of either value, throws at
any depth; a leaf with more than 16 optionals and variants between it and that element (a chain only a map's, a list's
or a set's values lead through) has the rest of them read as the deeper values are.

1. By the default views of the types.
2. Every `T` the values reach through `view` ([mapper_view](../core/mapper_view/README.md)): its readable entries, a
   computed one by its getter, a `T` whose view has no named entries by its value form; every other type by its own
   default view. Two values that differ only in what the view leaves out are equal. An entry's own view holds over
   its value down to the first pointer: the object a pointer leads to is one object however it is reached, compared
   under `view` alone.
   A value form stands over a value of any type, a number or a text too, wherever the walk meets it: alone, in an
   optional, as an element of a container, as a map's value (never a map's key); what it gives, a number, a record,
   a list or an object a pointer leads to, is compared in its place. The same object given twice is one object, so
   a form that leads back to an object of the walk ends there, as a cycle does; a form that makes a new object at
   each call, with a `T` in it, gives a graph without end, and the walk does not return. An element of a set is
   compared with more than one of the other's, and a value form over it called each time; and where the objects are read
   into classes (How it works), each getter and each value form is called once more for the object or the element it
   stands for, and what it gives then is what is compared from there on. Past 4 096 pairs those of `a` may be called
   once more besides, by the reading of `a` alone (How it works).
   The code of a value form may erase the elements of the container the form reads one of. The elements a value
   form reads of a node container of std's are copied before the first form is called, as
   [debug_string](debug_string.md) has them, and where the walk keeps the places of elements (`b`'s list, set or
   map, and both values' past the thread's stack) it keeps copies instead of those a value form reads (numbers,
   texts, enums, and optionals, pairs, tuples, arrays and vectors of them, in a container of the library's or
   std's): they are given as they stood when they were copied. An element of a vector, a deque or a fixed array is
   read by its index, and a change of it throws `std::logic_error` (below, Exceptions).

## How it works

Two objects are compared as a pair, once, and what comes of it is kept for the other places that lead to both. An
element of a set of `a` is looked for among those of `b`'s that hash as it does (all of them in a set of 8 or less),
then among the others, as a cycle and its unrolling are equal and may hash apart. What was found equal for a candidate
that then fails is taken back where it leaned on a pair still being compared.

Over trees, lists and most graphs that opens about one pair for two objects. One object may meet many, though: where
sets of pointers, or of values that hold them, lead back to the objects that hold them, or where two rings of different
lengths are followed side by side. So the call weighs its work as it goes, and leaves the pairs and parts the objects
into classes for any of three reasons: the pairs come to some three for each object met (first asked at 256 pairs;
where getters give objects, past six for each of `a`'s); the candidates that failed come to more than eight for each
element of the sets and 256 more; or an element of a set is left without an equal one while another element holds it by
a pair not settled yet, so that another matching might hold. The third has no lower bound: a value of a few objects
whose sets lead back to them can meet it.

Parting the objects, the call reads each one of both values once, also where a difference was met before it, so a getter
that throws for any object the values reach may end the call. An object's numbers and texts go into a hash, its pointers
into links; objects of one type and hash are one class, and a class is parted where its objects lead to different
classes, until none is. Each object is then compared with one of its class, pointers by their classes, and one found
unequal leaves the class, which parts those that lead to it; so no answer rests on a hash. From there on a pair of
objects costs a look at two numbers. The answer is the one the pairs lead to. Nothing of this is made or paid for by a
call that stays with its pairs, but the count.

What a getter or a value form gives for the classes is kept until the call returns, and the comparisons after are given
the same, so an object a getter makes anew at each call has its class too. Nothing is kept of a getter asked at a value
that lies in no place of its own (an entry of a map whose iterator gives it by value, above): it is asked there each
time, and one that makes its object anew is not bounded so.

Such objects would also hide how often a pair is met, as each pair brings two of its own. So once a getter, a value form
or a range that makes its elements gave a value that may lead to an object (one with a pointer in it, by its type; a
variant, a tuple in a container and a type described object by object are taken for such), the call counts too how often
the objects of the pairs are met again: those of `a`, 256 times in all; and in the candidates of sets, where an element
is tried with several as a rule, pairs of two objects that were both met before, more than four for each object met
again there and 256 more. Then it begins again from the start, once, with what is given kept from there on and given
again at the same place, and the pairs are weighed as any.

How soon these counts tell depends on the objects given: new ones that stand at many places of both values are met again
themselves, and hide the others. So from 4 096 pairs on, and whenever they have grown by a quarter since, the call reads
`a` by itself too, each object once, on from where it stopped, until it has met more than one object for 32 pairs. Where
`a` ends before that, the comparison begins again as above. So whatever the getters give, and however often, the pairs
before that are at most 40 for each object one reading of `a` meets, or 5 120. A getter that throws for an object of `a`
may so end the call from that reading too, also where a difference was still to be met before it.

Where each object of `a` stands against one of `b`, as a rule in two equal values of one shape, the call does not begin
again, whatever the getters give. In two of another shape it does, also where the getters give the values' own objects
and the pairs would have stayed below three an object: that costs the comparison up to there, at most one pair for each
object of `a` and 256 more, and the memory of what is given (two rings of one and two thousand objects whose pointers a
getter gives: 2.2 times as long). A value whose getters give numbers, texts and records and containers of them alone, or
that has none, is never begun again.

A call whose objects are in classes and whose pairs still pass the bound was given other values than it read: the
program's code changed them meanwhile, and it ends with `std::logic_error`.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the values |
| `view` | (2) the view the `T`s are compared through |

## Return value

`true` when they are the same.

## Complexity

As a rule linear in the values under them, and n log n in the elements of a set and in the entries of a map. How many
objects are read is bounded whatever the shape of the graph: of n objects, those of both values, at most some 16 n + 640,
one met many times counted each time (24 n + 640 where both values lead to the same objects). What one of them costs is
what it holds by value, as far as it is like the other of its pair: k objects that each hold m values by value, alike but
for the last, cost k * k * m where each is compared with each (k * k pairs at most within that bound). The elements of a set of
more than 8 are hashed for it once, or twice where its object is met again, and as often for a set it lies in by value;
an object behind a pointer once. A set's
element is compared with at most 8 others that are not equal to it, taken over all sets, and 256 more, before the
objects are parted; after, with those that hash as it does, or all of a set of 8 or less. Where the objects are parted
into classes (above), with m pointers among them, that takes at most some m log n steps more, so objects that each hold
all the others in a set cost the square of their number, the size of their sets, and no more. Every hash is keyed for
the process, so unequal values of one 64-bit hash are a chance; they cost a comparison of each with one of every kind of
that hash. Where getters, value forms or ranges give objects, n counts those given too, each once for the place it is
given at, and a call that begins again (above) reads besides what its pairs were until then: as a rule no more than that
again, and whatever is given at most the two objects of 40 pairs for each object of `a`, or of 5 120, and those of one
reading of `a`.

It holds, until it returns, a word for each object of either value, in a vector that doubles past the first 16, and at
most 64 bytes in a hash table for each pair of objects compared, at most 4 pairs an object and 320 more; where getters
give objects, as a rule at most 8 pairs for each object of `a`, never more than 40 or 5 120 in all (above), for each
object of the pairs 32 bytes more, 2 KB at the least, and from 4 096 pairs on what parting takes, below, for an object of
`a` for each 32 of them;
while two sets are matched, 40 bytes an element of them; for each set of more than 8 elements at most 86
bytes in a hash table, and for one met again at most 16 bytes an element; a call that parts the objects, at most some
200 bytes an object and 60 a pointer; one that parts them or begins again, 210 for each value a getter or a value form
gives. Where the walk keeps copies of elements a value form reads, they are one block of their count and size a
container, held until the call returns, when what each copy owns is given back.

## Exceptions

- What the description throws.
- `std::logic_error` when the program's code changes a container while the walk has one of its elements open, an
  optional or a variant while the walk reads its value (above).
- `std::logic_error` where the walk keeps the elements of a container of the program's own whose iterator gives
  no place in it, and they cannot be copied (above).
- `std::logic_error` when the program's code changes the values while the call compares objects it has parted into
  classes, and the pairs so met pass its bound (How it works).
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
    tracked_ptr a = make_tracked<user>(user{"Ala", 30, {}});
    a->manager = a;   // a cycle
    tracked_ptr b = make_tracked<user>(user{"Ala", 30, {}});
    b->manager = make_tracked<user>(user{"Ala", 30, b});
    println(encoding::deep_equal(a, b));
    b->manager->age = 31;
    println(encoding::deep_equal(a, b));
}
```

Output:

```text
true
false
```

## See also

- [deep_hash](deep_hash.md)
- [diff_fields](diff_fields.md)
- [field_list](../core/field_list/README.md): the description the tools read
- [sgcl::encoding](README.md)
