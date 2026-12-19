[sgcl](../README.md) › [encoding](README.md)

# sgcl::encoding::deep_hash\<T\>

```cpp
template<class T>
size_t deep_hash(const T& value);                                // (1)
template<class V, class T>
size_t deep_hash(const V& value, const mapper_view<T>& view);    // (2)
```

A hash of a value of a [described](../core/field_list/README.md) type, through every pointer, equal for values
[deep_equal](deep_equal.md) finds the same when they have the same shape: trees, graphs whose objects are shared, the
same cycles. Values that deep_equal finds the same in different shapes, such as an object pointing to itself and two
objects pointing to each other, may hash apart. Two types at one address (an object and its base, or its first member)
are two objects, each hashed as its type says. A map and a set are hashed in any order, -0 as 0. A value of any depth
is hashed whole on a thread of any stack: records, pointers, vectors, deques and fixed arrays on a stack of the walk's
own on the heap, a list's, a set's and a map's elements by calls (by core's checked walk where reading them may run the
program's code, by core's own walk where the types' tables show none can), while the thread's stack lasts, and past it
by places kept on that stack (a pointer element by its object, held).
Where it keeps places (past the thread's stack), a range of the program's own whose iterator gives its elements by
value (a temporary at each step, gone when the step ends) is kept as copies core makes of its elements by their copy constructor, held to the end of the call: a copy an element and one block a range;
one whose elements cannot be copied ends the call there with `std::logic_error` (DESIGN 1624).
Nor has an element a place to keep in a map of the program's own whose iterator gives its entries by value, or in any
container of the program's own whose iterator gives a reference to what it holds itself
([field_list](../core/field_list/README.md#rules) says what its references may lead to).
There a pointer is kept by its object, and a number, a text, an enum, or an
optional, a pair, an array or a vector of them by a copy; anything else (a record) is read while the container's own
walk stands at it, and where the walk would have to keep it, past the thread's stack, the call ends with
`std::logic_error`.
Every object a pointer leads to is held from where
the walk first meets it to the end of the call, so a getter, a value form or a `to_json` that lets go of one never
leaves the walk reading it. What it does not catch: (a value form's elements aside: (2) below) an element by value of a list, a set or a map nested deeper than the
thread's stack walks by calls is read from an erased place if the program's code or another thread erases it while the
call runs. A list's, a set's or a map's element other than the one the walk is reading, which the program's code erases
or adds while the walk is in that container (its getter, its own `to_text` or `to_json`, a map key's text) is passed
over, never read, or not given by the walk under way: core's checked walk holds each node of a container of the
library's for the walk and gives an element only while its node is still in the container; a map's entry put back from
its node handle under another key is given under the key it has then, by its own key's text too. The one it is reading is open while the walk reads it by calls, by the node core's checked walk gives it with (a
concurrent container's aside: another thread erasing its element is ordinary use of it): the program's code that erases
it, its last field's getter included, throws `std::logic_error` before another of its parts is read, as for a vector's
element. Where the tables show
that reading a container's elements runs none of the program's code (the library's scalars and strings, a record read by
a table made once with no getter, setter or value form, and the library's own containers of such under any hash, equality and order, which no read of them
runs), core's own walk holds nothing: nothing of the program runs there to change the container. Nor
does it catch an element of a container type the program writes itself (its `begin()`, its `size()` and its iterator its
code) that its own code erases while the walk stands on it: such a container is walked on its own iteration, whose rule
that erase breaks, and the walk cannot see it. That holds while core keeps no node of such a container's elements;
lifting it takes a form that finds each entry of such a map with `find` again by its key in the map's own order (its
cost unmeasured), and for any other such container nothing cheaper than a search of the whole container after each call
of the program's code.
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

An element of a vector, a deque or a fixed array, an optional's value and a variant's alternative are open while the
walk hashes them by value. Each time the program's code has run (a getter, a value form, a type's own `to_text` or
`to_json`, a type's `describe`), the walk reads again, before it goes on, where each open value lies and how many
elements its container holds, and a change throws `std::logic_error`: an open element moved, shifted or erased, its
container's count changed while it is open, an optional reset, a variant switched. The walk never reads the moved
element again and never goes on from another element's fields. An element erased or added while no element of its
container is open (by code that runs after the open element's last read, or outside the container) throws nothing: the
walk reads the count again and stops at it or walks the new elements; nor does a [concurrent](../concurrent/README.md)
container that another thread changes (its elements are never open by value) or an immutable one. What the test does not
see: an erase and an insert that leave the count and the open element's place as they were (the rest of the open element
is then read from the one now there), and a change by the program's code, deeper than 16 open values under one object
(16 levels of containers; an optional's value and a variant's alternative open one each, a leaf of a type's own
`to_text` or `to_json` included), to an open value that is neither among the 16 nearest the object a pointer led to, or
the value, nor among the 4 newest (the value the walk reads next and the three that hold it) nor, past them, among the
values down to the nearest two elements of a vector, a deque or a fixed array (the optionals and variants between them,
at most 16 more), an open element of a list, a set or a map, whose node is read where it lies among these values, counted in none
of these bounds: a change made in place there (an element added inside its container's buffer, the elements after the
open one erased) is read on from that value's old place while the walk is deeper, and the test reads it again once the
walk closes back to it, an object a pointer leads to in between included; a holder there that the program's code
destroys (the open element or one before it erased, its container emptied or moved to a new buffer, an optional reset, a
variant switched) leaves the newest values inside destroyed objects, the next test reads through them, and the behaviour
is undefined (the process may end): what lifts it is a change of core (an element handed out with its owner), not a
longer test.

## How it works

Each object is hashed once and its hash taken again wherever it is reached. A value without cycles is hashed in that
one walk. When the walk meets a pointer back into an object it is still hashing, the hash of that cycle would depend
on the object the walk entered it by, which a map's or a set's order chooses, so the value is hashed again in a
second pass: the objects are grouped into their cycles (strongly connected components, found with a stack on the
heap), and each group is hashed after the groups it points to, from its objects' values and its own sum of them, never
from the order the walk met them. The second pass walks every object twice more, an object of a cycle four times more,
and holds a few words for each object and one for each pointer until the call returns; a value without cycles never
pays for it. The hash
table of the objects reached takes 32 to 64 bytes an object.

1. By the default views of the types.
2. Every `T` the values reach through `view` ([mapper_view](../core/mapper_view/README.md)): its readable entries, a
   computed one by its getter, a `T` whose view has no named entries by its value form; every other type by its own
   default view. Equal for values `deep_equal` through the same view finds the same.
   An entry's own view holds over its value down to the first pointer: the object a pointer leads to is one object
   however it is reached, hashed under `view` alone.
   A value form stands over a value of any type, a number or a text too, wherever the walk meets it: alone, in an
   optional, as an element of a container, as a map's value (never a map's key); what it gives, a number, a record,
   a list or an object a pointer leads to, is hashed in its place. The same object given twice is one object, so a
   form that leads back to an object of the walk ends there, as a cycle does; a form that makes a new object at
   each call, with a `T` in it, gives a graph without end, and the walk does not return.
   The code of a value form may erase the elements of the container the form reads one of. The elements a value
   form reads of a node container of std's are copied before the first form is called, as
   [debug_string](debug_string.md) has them, and where the walk keeps the places of elements (past the thread's
   stack) it keeps copies instead of those a value form reads (numbers, texts, enums, and optionals, pairs, tuples,
   arrays and vectors of them, in a container of the library's or std's): they are given as they stood when they
   were copied. An element of a vector, a deque or a fixed array is read by its index, and a change of it throws
   `std::logic_error` (below, Exceptions).

## Parameters

| Parameter | Description |
|---|---|
| `value` | the value |
| `view` | (2) the view the `T`s are hashed through |

## Return value

The hash.

## Complexity

Linear in the values under it: each object once in a value without cycles, at most five times in one with them; it holds
a word for each object, in a vector that doubles past the first 16, until it returns. Of a map whose keys' texts are a
type's own (`to_text`) it keeps the texts until the map is hashed, in the call's own memory, for 16 short ones none of
the heap's, past them at most 48 bytes each (80 where the value holds several such maps, 112 in a map type of the
program's, whose size is not asked) and their characters in a buffer that doubles: entries of one text are hashed with
their number among them, in the map's order, as `deep_equal` compares them. Where the walk keeps copies of elements a
value form reads, they are one block of their count and size a container, held until the call returns, when what each
copy owns is given back.

## Exceptions

- What the description throws.
- `std::logic_error` when the program's code changes a container while the walk has one of its elements open, an
  optional or a variant while the walk reads its value (above).
- `std::logic_error` where the walk keeps the elements of a container of the program's own whose iterator gives
  no place in it, and they cannot be copied (above).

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
    user b{"Ala", 30, make_tracked<user>(user{"Ola", 50, {}})};
    println(encoding::deep_hash(a) == encoding::deep_hash(b));
    b.manager->age = 51;
    println(encoding::deep_hash(a) == encoding::deep_hash(b));
}
```

Output:

```text
true
false
```

## See also

- [deep_equal](deep_equal.md)
- [field_list](../core/field_list/README.md): the description the tools read
- [sgcl::encoding](README.md)
