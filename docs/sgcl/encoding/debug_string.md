[sgcl](../README.md) › [encoding](README.md)

# sgcl::encoding::debug_string\<T\>

```cpp
template<class T>
string debug_string(const T& value);                                // (1)
template<class V, class T>
string debug_string(const V& value, const mapper_view<T>& view);    // (2)
```

A value of a [described](../core/field_list/README.md) type as one readable line, its graph whole: a type with
`describe` as `{field: value, ...}`, a container `[...]`, a map `{"key": value}`, a pair or a tuple `(...)`, a string in
quotes, bytes as `h'0a1b'`, an enum by its [name](../core/field_list-field/names.md) (its number where it has none, an
unsigned type's as the unsigned number it is), a variant as its alternative's name and its value, nothing as `null`.
An object a pointer reaches more than once is marked where it is first written, `#1=`, and written `#1#` everywhere
after, as Common Lisp prints shared structure: a cycle ends instead of filling the
stack. Two types at one address (an object and its base, or its first member) are two objects to the text, each with its
mark. The value itself is marked so too when a pointer inside it leads back to it (an object given as `*p`). A value of
any depth is written whole on a thread of any stack: records, pointers, vectors, deques and fixed arrays on a stack of
the walk's own on the heap, a list's, a set's and a map's elements by calls (by core's checked walk where reading them
may run the program's code, by core's own walk where the types' tables show none can), while the thread's stack lasts,
and past it by places kept on that stack (a pointer element by its object, held).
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
Every object a pointer leads to is
held from where the walk first meets it to the end of the call, so a getter, a value form or a `to_json` that lets go of
one never leaves the walk reading it. What it does not catch: (a value form's elements aside: (2) below) an element by value of a list, a set or a map nested
deeper than the thread's stack walks by calls is read from an erased place if the program's code or another thread
erases it while the call runs (a map walked in its keys' order by calls keeps each entry across the program's code where
its kind allows, whatever its keys: a node of the library's map held and an entry erased meanwhile, or put back from its
node handle under another key, passed over but in the two cases below, an immutable map's version held, a map of std or
of the program found again by its key, an entry erased meanwhile passed over, or copied, and one that allows neither
refused, Exceptions; where its keys' texts are a type's own, the test of the open values runs after each key's text and
after each `find` of the program's, before the map is touched again, so a key's `to_text` that destroys the map's holder
throws as above). Nor does such a walk pass over an entry put back from its node handle under another key in two cases,
though nothing freed is read: where the map's keys are a type's own text, the entry is given under the text its key had
when the walk began, a key the map no longer holds; where they are strings, it is given under its new key, at the old
key's place in the order, when the new key has the old one's length and its characters lie where the old ones lay. That
is every re-keying of a `std::string` key short enough to keep its characters inside itself (up to 22 characters in
libc++) to another of the same length, every key copied into the old one's storage with the same length (`nh.key() =
k`), and, rarely, new characters made where old ones already freed lay. A list's, a set's or a map's element other than
the one the walk is reading, which the program's code erases or adds while the walk is in that container (its getter,
its own `to_text` or `to_json`, a map key's text) is passed over, never read, or not given by the walk under way: core's
checked walk holds each node of a container of the library's for the walk and gives an element only while its node is
still in the container. The one it is reading is open while the walk reads it by calls, by the node core's checked walk gives it with (a
concurrent container's aside: another thread erasing its element is ordinary use of it): the program's code that erases
it, its last field's getter included, throws `std::logic_error` before another of its parts is read, as for a vector's
element. A node container of std's (a list, a forward_list, a set, a map and their multi and unordered
kinds), under any order, hash, equality or allocator, whose elements a view's value form reads (a view over their type,
or over a type inside an optional, a pair, a tuple, an array or a vector of them, looked for through the first element,
at most 8 levels and 64 parts deep, copying past that) is never read on std's own iteration, which holds nothing. A
list's, a forward_list's and a set's elements are copied first, element by element, by core's walk, which runs none of
the program's code, and the value form reads the copies: what the container held when the walk began is given, an
element the program's code erases meanwhile still is, one it adds is not. A map of std's is copied first the same way,
its keys' texts end to end beside its values (a key's text of the program's run on a copy of the key), and given in the
order of its keys' texts (package 1576; core's walk finding each entry again by its key before): an entry the
program's code erases meanwhile still is given, one it adds is not. A copy is given through one element or value
filled again for the next, so a getter must not keep the address of its argument past its return.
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

An element of a vector, a deque or a fixed array, an optional's value and a variant's alternative are open while the
walk writes them by value. Each time the program's code has run (a getter, a value form, a type's own `to_text` or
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

1. By the default views of the types; a record of a type with no default view as its type's name.
2. Every `T` the values reach through `view` ([mapper_view](../core/mapper_view/README.md)): its readable entries, a
   computed one by its getter, a `T` whose view has no named entries by its value form; every other type by its own
   default view.
   An entry's own view holds over its value down to the first pointer: the object a pointer leads to is one object
   however it is reached, written under `view` alone.
   A value form stands over a value of any type, a number or a text too, wherever the walk meets it: alone, in an
   optional, as an element of a container, as a map's value (never a map's key); what it gives, a number, a record,
   a list or an object a pointer leads to, is written in its place. The same object given twice is one object, so a
   form that leads back to an object of the walk ends there, as a cycle does; a form that makes a new object at
   each call, with a `T` in it, gives a graph without end, and the walk does not return.
   The code of a value form may erase the elements of the container the form reads one of. Besides the copies named
   above, where the walk keeps the places of elements (past the thread's stack) it keeps copies instead of those a
   value form reads (numbers, texts, enums, and optionals, pairs, tuples, arrays and vectors of them, in a
   container of the library's or std's): they are given as they stood when they were copied. An element of a
   vector, a deque or a fixed array is read by its index, and a change of it throws `std::logic_error` (below,
   Exceptions).

## Parameters

| Parameter | Description |
|---|---|
| `value` | the value |
| `view` | (2) the view the `T`s are written through |

## Return value

The text.

## Complexity

Linear in the values under it, each object once; it holds a word for each object, in a vector that doubles past the
first 16, until it returns. A list, a forward_list or a set of std's read through a view's value form is copied first:
numbers, bools, enums and strings into memory of the call, freed when it returns (8 bytes an element, and a string's
characters in one buffer that grows by doubling, at most twice what it holds), given through one element of their type;
other elements whole into a block of their size and count, whose memory the collector takes back at its next cycle, what
each copy owns given back when the walk returns. The walk that first counts the objects takes the same decision, so
such composite elements are copied twice, one copy after the other: by that walk and by the walk that writes them. A
map of std's whose composite values a view's value form reads has them copied whole, with its keys' texts, into a block
of their count by the walk that counts, and keeps one value of their type for the walk that writes.
Where the walk keeps copies of elements a value form reads, they are one block of their count and size a container,
held until the call returns, when what each copy owns is given back.

## Exceptions

- What the description throws.
- `std::logic_error` when the program's code changes a container while the walk has one of its elements open, an
  optional or a variant while the walk reads its value (above).
- `std::logic_error` where the walk keeps the elements of a container of the program's own whose iterator gives
  no place in it, and they cannot be copied (above).
- `std::logic_error` for a map of the program's own type, walked in its keys' order by calls, that has no `find` and
  whose key or value cannot be copied, whatever its keys (strings, integers, booleans, a type's own text): no way of
  walking it in that order keeps its entries alive while the program's code runs, so the walk is refused before any of
  its entries or keys' texts is read (the message names the type and `find`). Giving the type a `find` by key, or
  entries that can be copied, lets it be walked. Past what the thread's stack walks by calls such a map is walked by the
  places of its own entries, kept as every place past it is, where its iterator gives them in the map (above).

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
    user u{"Ala", 30, boss};
    println(encoding::debug_string(u));
}
```

Output:

```text
{name: "Ala", age: 30, manager: #1={name: "Ola", age: 50, manager: #1#}}
```

## See also

- [diff_fields](diff_fields.md)
- [field_list](../core/field_list/README.md): the description the tools read
- [sgcl::encoding](README.md)
