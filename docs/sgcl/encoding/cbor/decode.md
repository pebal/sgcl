[sgcl](../../README.md) › [encoding](../README.md) › [cbor](README.md)

# sgcl::encoding::cbor::decode

```cpp
template<class T>
static expected<T, error> decode(span<const byte> data);                                          // (1)
template<class T>
static expected<T, error> decode(span<const byte> data, const options& o);                        // (2)
template<class T>
static expected<T, error> decode(span<const byte> data, const mapper<T>& m);                      // (3)
template<class T>
static expected<T, error> decode(span<const byte> data, const mapper<T>& m, const options& o);    // (4)
template<class V, class T>
static expected<V, error> decode(span<const byte> data, const mapper<T>& m);                      // (5)
```

A value of the type `T` from the CBOR [encode](encode.md) writes, its object graph whole: a value marked shareable
(tag 28) made once, before what is inside it is read, and every reference to it (tag 29) the same object, so shared
objects come back one object and cycles cycles. A reference is checked to name a value marked before it, and an object
of the pointer's own type.

1. With the default [options](../cbor-options.md).
2. With the options: the nesting (`max_depth`), invalid UTF-8.
3. Through a [mapper](../../core/mapper/README.md) of `T`, every `T` of the graph: its writable entries, by their
   numbers or their names, through their setters (a refusal is `invalid_value` at the path), a value form from an item
   that is no map. A map is read into the entries whatever kind `T` is — a record, and a pair, a tuple, a fixed array or
   a container alike, what [encode](encode.md) writes for a view with a readable entry — and any other item as `T`'s
   kind reads it; a scalar's named entries are its representations, read from the scalar itself (what encode writes
   where omit_empty takes every readable representation out) or from a map of exactly one of them (a map of none or of
   more is `type_mismatch`, a key of none `unknown_field`). A map written under a view with no readable entry (a
   mapper's entries that only set) is written as the map, and it is not read back through that mapper: its keys are no
   entries, each passed over as a key of no entry is, and the map read is empty. A program that writes such a map gives
   its view a readable entry, or writes and reads the map's type under no view.
4. The same with the options.
5. A `V` holding `T`s, each read through `m` (taking part when `V` is not `T`).

For a type that changes between the writer and the reader: a key of a field the type has no longer is skipped, a field
the bytes do not have keeps the value its type gives it (a [required](../../core/field_list-field/required.md) one is `missing_field`), and
a field found by its number may have been renamed. A tag of another meaning is passed over to its content.

A field's constraints ([min](../../core/field_list-field/min.md) to [one_of](../../core/field_list-field/one_of.md)) are
not checked, as json's typed reads check them: a program checks the value read with [validate](../validate.md).

## Parameters

| Parameter | Description |
|---|---|
| `data` | the bytes of one item |
| `o` | the depth, UTF-8 |
| `m` | (3–5) the mapper the `T`s are read through |

## Return value

The value, or the [error](../error/README.md) with its offset and the path of the fields: `unexpected_end` for an item
cut short or a length past the bytes left (weighed before a container is filled), `type_mismatch` for an item of
another type than the field's or a reference to an object of another type, `syntax` for an indefinite length, a
reference to no shareable value before it, or bytes after the item, `out_of_range`, `duplicate_key` for a field given
twice, `missing_field`, `invalid_utf8`, `depth_limit`. Below its first 32 levels the reading takes no stack a level,
but for a vector, a deque or a list of values and a list of pointers, read by calls inside the container's own reading
(each element made apart and added whole), and for a setter whose value it cannot make apart, read by calls: where the
thread's stack runs low under one, `depth_limit` with `nesting too deep for the thread's stack (read by calls: the
elements of a vector, a deque or a list of values or of a list of pointers, or a setter's value with none of its own
to make)`. A setter must not change the count of a container being read (an element's setter that adds to or erases
from the vector, deque or list its element is read into): read by calls, the elements read are added at the
container's end one by one after what the setter left there; a vector or a deque of pointers read below the first 32
levels refuses it instead, `unsupported_value` with `the program's code changed the count of a container being read
(a setter)` and the path of the element read next. That is the one place where the result depends on the depth of the
value.
What a type's own `from_text` or `from_json` returns is assigned by core into the value's place straight after it, with
no test between them: a function that empties, moves or frees what holds that place (the optional the value lies in, a
vector's element above it, through state the program keeps) has its result assigned to a place that is gone. It is a
limit of core's, which core's change lifts (DESIGN 1511); until then a `from_text` or a `from_json` must not do it.

The program's code the reading runs (a setter, a value form, a field's `from_text` or `from_json`, a key's `from_text`,
the `describe()` of a type described object by object, a container of the program's own, a map of keys that run the
program's code to compare) may empty or change, through state the program keeps, what holds a value being read: the
optional it lies in, the variant whose alternative it is, the container whose element it is, at any level above it. The
reading keeps the way to each value it fills, each holder and index from the value at the top down, and asks it again
after each such call, before it gives a set, a map or an immutable sequence its elements, counts a vector or a deque of
pointers, looks a key up, or returns to core's reading of a vector, a deque or a list, and inside core's reading of a
container of the program's own that core builds apart or gathers, after each of its calls that no read follows (its
default constructor, an add that gives a new container, its constructor from two iterators, the assignment of what core
built); a map's keys, which core makes again and puts into a map of its own while it takes the map's values in, are asked between one key and the next and
before core assigns the map: a value found gone (its optional emptied, another alternative, moved elsewhere) ends the
decode with `std::logic_error`, nothing written into or read from what the program's code destroyed. An object behind a
pointer is held while its value is read: the pointer emptied, the object is read whole and goes with its last holder.
Not counted as the program's code: the constructors, the destructors and the moves of the program's types, the
optional's and the variant's own making of a value, which the reading runs where it makes a value, and a comparison or a
hash of the program's that core runs while it puts an element into a set, inside one call of core's with no call of the
reading's between it and core's write into the set; one of them that empties a holder being read is not seen, a limit
that holds until core's value operations let the reading see it (DESIGN 1510), and until then such code must not do it.
Asking the way again walks it from the nearest object the reading holds above the value (one behind a pointer, an
element made apart), a step for each level between, at most `max_depth` steps, and only after a call of the program's
code; a level whose code did not run compares a count and walks nothing.

## Complexity

Linear in the size of the data. The first 32 levels are read by calls and the ones below them by a stack of the reader's
own, through a mapper as well: `max_depth`'s levels fit on a thread of 128 KB, a raised one too. Below the 32, a
container of two items or more is made with no more elements than its items in the bytes, counted first by one pass over
the value that keeps 16 bytes for each such container, for one value at a time, and stops where the reading would. A
record and the pointer to it take about 225 bytes of the reader's stack, the object it holds, the way kept to it and
the record itself.
A set's, a map's and an immutable sequence's elements are made apart and moved in when the container's items end; a
vector's and a deque's pointers are made null first and each object then made where its pointer lies, by the
pointer's index. A vector, a deque or a list of values and a list of pointers are read by calls inside the container's
own reading, an element made apart and added whole, so that no place inside the program's container is kept while the
program's code runs, and so is what lies below them: about 1.4 KB of the thread's stack for a record and its vector in
an optimized build, so that about 70 records nested through vectors of records fit on a thread of 128 KB.

## Exceptions

- `logic_error` when the program's code the reading runs empties or changes what holds a value being read (Return
  value, above).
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
    shared->next.push_back(root);
    auto back = encoding::cbor::decode<tracked_ptr<node>>(encoding::cbor::encode(root).value()).value();
    println(back->next[0].get() == back->next[1].get());
    println(back->next[0]->next[0].get() == back.get());
    println(back->next[0]->name);
}
```

Output:

```text
true
true
shared
```

A pair through a mapper of named entries, from a map of the entries, which [encode](encode.md) writes through it, and
from the pair's own array:

```cpp
#include <sgcl/core.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

using interval = pair<int, int>;

int main() {
    const mapper<interval> m({{"from", &interval::first, &interval::first},
                              {"to", &interval::second, &interval::second}});
    auto as_map = encoding::cbor::encode(interval{3, 7}, m).value();
    auto as_array = encoding::cbor::encode(interval{4, 8}).value();
    auto named = encoding::cbor::decode<interval>(as_map, m).value();
    auto plain = encoding::cbor::decode<interval>(as_array, m).value();
    println("{} {} {} {}", named.first, named.second, plain.first, plain.second);
}
```

Output:

```text
3 7 4 8
```

## See also

- [encode](encode.md)
- [parse](parse.md): a CBOR value of bytes
- [sgcl::encoding::cbor](README.md)
