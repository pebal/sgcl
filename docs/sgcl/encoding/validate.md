[sgcl](../README.md) › [encoding](README.md)

# sgcl::encoding::validate\<T\>

```cpp
template<class T>
vector<error> validate(const T& value);                                // (1)
template<class V, class T>
vector<error> validate(const V& value, const mapper_view<T>& view);    // (2)
```

Every field's constraints checked over a value of a [described](../core/field_list/README.md) type and all under it,
each object once (two types at one address, an object and its base or its first member, are two objects, each checked by
its type's fields): [min, max](../core/field_list-field/min.md), [length](../core/field_list-field/length.md),
[pattern](../core/field_list-field/pattern.md) and [one_of](../core/field_list-field/one_of.md), and a
[required](../core/field_list-field/required.md) optional or pointer that holds nothing. JSON's typed reads check the
constraints as they read each field and stop at the first; this finds all of them, in a value however it was made. A
path is a JSON Pointer (RFC 6901): a map's value by its key's text, a `~` in it `~0` and a `/` `~1`, `/tags/` for the
empty key, the empty text for the value itself. A value of any depth is
checked on a thread of any stack: records, pointers, vectors, deques and fixed arrays on a stack of the walk's own on
the heap, a list's, a set's and a map's elements by calls (by core's checked walk where reading them may run the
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
call runs (a map walked in its keys' order by calls keeps each entry across the program's code where its kind allows,
whatever its keys: a node of the library's map held and an entry erased meanwhile, or put back from its node handle
under another key, passed over but in the two cases below, an immutable map's version held, a map of std or of the
program found again by its key, an entry erased meanwhile passed over, or copied, and one that allows neither refused,
Exceptions; where its keys' texts are a type's own, the test of the open values runs after each key's text and after
each `find` of the program's, before the map is touched again, so a key's `to_text` that destroys the map's holder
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
element. Where the tables show that reading a container's elements runs none of the program's code (the
library's scalars and strings, a record read by a table made once with no getter, setter or value form, and the
library's own containers of such under any hash, equality and order, which no read of them
runs), core's own walk holds nothing: nothing
of the program runs there to change the container. Nor does it catch an element of a container type the program writes
itself (its `begin()`, its `size()` and its iterator its code) that its own code erases while the walk stands on it:
such a container is walked on its own iteration, whose rule that erase breaks, and the walk cannot see it. That holds
while core keeps no node of such a container's elements; lifting it takes a form that finds each entry of such a map
with `find` again by its key in the map's own order (its cost unmeasured), and for any other such container nothing
cheaper than a search of the whole container after each call of the program's code.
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
takes core's operations telling the walk that a container's own operations are the program's. A field's
[length](../core/field_list-field/length.md) over such a container is the one place where its count is counted as the
program's code: the check's call is followed by that test (DESIGN 1543). A length over std's node containers
(`std::list`, `std::map`, `std::set` and the like) is counted so too, which costs that test and changes no result.

An element of a vector, a deque or a fixed array, an optional's value and a variant's alternative are open while the
walk checks them by value. Each time the program's code has run (a getter, a value form, a type's own `to_text` or
`to_json`, a type's `describe`, a constraint's check through a type's own `to_text` or a program container's count),
the walk reads again, before it goes on, where each open value lies and how many elements its container holds, and a
change throws `std::logic_error`: an open element moved, shifted or erased, its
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

1. By the default views of the types.
2. Every `T` the values reach through `view` ([mapper_view](../core/mapper_view/README.md)): its readable entries, a
   computed one by its getter, a `T` whose view has no named entries by its value form; every other type by its own
   default view. The constraints are the entries' [field_options](../core/field_options.md), checked on a computed
   entry's value too.
   An entry's own view holds over its value down to the first pointer: the object a pointer leads to is one object
   however it is reached, checked under `view` alone.
   A value form stands over a value of any type, a number or a text too, wherever the walk meets it: alone, in an
   optional, as an element of a container, as a map's value (never a map's key). The record, the list or the object
   it gives is checked in its place; one that gives a number, a text or a container of them leaves nothing to
   check, and it is not called. The same object given twice is checked once, so a form that leads back to an object
   of the walk ends there, as a cycle does; a form that makes a new object at each call, with a `T` in it, gives a
   graph without end, and the walk does not return.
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
| `view` | (2) the view the `T`s are checked through |

## Return value

The failures, none when the value is valid: each an [error](error/README.md) without a place, its path the field's
(`/manager/age`), `invalid_value` with the words of the constraint broken, or `missing_field`. A path is whole while it
has at most 256 characters, or while the longer ones of the result come to at most 1 MiB; a longer one after that begins
at the error before it, counted from 0, where that is shorter: `#(error 12, 2 up)#/next/age` is the path of error 12
without its last two steps, then `/next/age`, as a [field_change](field_change.md)'s begins at an earlier change; one
that shares with the path before it no more characters than such a beginning has is whole all the same. Such a text is
no JSON Pointer.

## Complexity

Linear in the values under it, each object once, the paths of the failures included (above); it holds a word for each object, in a vector that doubles past the first 16, until it returns.
Where the walk keeps copies of elements a value form reads, they are one block of their count and size a container,
held until the call returns, when what each copy owns is given back.

## Exceptions

- What the description throws.
- `std::logic_error` when the program's code changes a container while the walk has one of its elements open, an
  optional or a variant while the walk reads its value (above).
- `std::logic_error` where the walk keeps the elements of a container of the program's own whose iterator gives
  no place in it, and they cannot be copied (above).
- `std::logic_error` for a map of the program's own type, walked in its keys' order by calls (a map whose values have
  fields to check), that has no `find` and whose key or value cannot be copied, whatever its keys (strings, integers,
  booleans, a type's own text): no way of walking it in that order keeps its entries alive while the program's code
  runs, so the walk is refused before any of its entries or keys' texts is read (the message names the type and `find`).
  Giving the type a `find` by key, or entries that can be copied, lets it be walked. Past what the thread's stack walks
  by calls such a map is walked by the places of its own entries, kept as every place past it is, where its iterator
  gives them in the map (above).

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
    user u{"", 151, make_tracked<user>(user{"Ola", -1, {}})};
    for (const auto& e : encoding::validate(u)) {
        println(e.message());
    }
}
```

Output:

```text
/name: a length of 0 outside 1..40
/age: more than the maximum 150
/manager/age: less than the minimum 0
```

## See also

- [field](../core/field_list-field/README.md): the constraints
- [json_schema::of](json_schema/of.md)
- [field_list](../core/field_list/README.md): the description the tools read
- [sgcl::encoding](README.md)
