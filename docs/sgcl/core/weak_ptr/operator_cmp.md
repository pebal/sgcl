[sgcl](../../README.md) › [core](../README.md) › [weak_ptr](README.md)

# sgcl::operator==, operator\<=\> (sgcl::weak_ptr)

```cpp
template<class T, class U>
bool operator==(const weak_ptr<T>& l, const weak_ptr<U>& r) noexcept;                     // (1)
template<class T, class U>
bool operator==(const weak_ptr<T>& l, const tracked_ptr<U>& r) noexcept;                  // (2)
template<class T>
bool operator==(const weak_ptr<T>& l, std::nullptr_t) noexcept;                           // (3)
template<class T, class U>
std::strong_ordering operator<=>(const weak_ptr<T>& l, const weak_ptr<U>& r) noexcept;    // (4)
```

Compare two weak pointers by the object they name, alive or gone, so that a weak pointer is the key of a map, a set
or an ordered container and stays one after its object is gone: the entry is still found by its key and erased by
it. `T` and `U` are one type but for `const` and `volatile`; weak pointers of two types, a class and its base among
them, do not compare (a weak pointer converts to no base either). `!=` is rewritten from `==`, and `<`, `<=`, `>`,
`>=` from `<=>`; each form also takes its operands the other way round.

1. Equal when the two share a cell (a copy, or the same object), when both name the same live object, or when both
   are expired and their objects lay at the same address; two null weak pointers are equal. A live weak pointer is
   never equal to an expired one, so a key of a new object made where a dead one lay is never taken for the dead
   one's.
2. Whether the weak pointer names the object `r` points to, alive: never true for an expired weak pointer, whatever
   now lies at its address; a null weak pointer equals a null `r`.
3. Whether the weak pointer has no cell (default-constructed, reset, made of a null pointer). An expired weak
   pointer is not null.
4. By the address of the object, and at one address a live weak pointer before an expired one; a null weak pointer
   first. Two weak pointers that share a cell are equivalent.

`std::hash<weak_ptr<T>>` hashes the address alone: equal for every weak pointer to one object, and the same before
and after the object is gone, so an expired key is found in the bucket it was put in ([weak_ptr](README.md),
Specializations).

## How it works

A weak pointer's cell holds the object's address, and once the cycle that found the object unreachable has decided
the cell, the address with a bit that says it expired; the cell is never written again. The operators read the
cells' words, never the objects: no lock, no state, no allocation, and an expired word's address is never followed.
A cell a cycle has blocked and not settled is read without its block, so a blocked weak pointer equals its object's
strong pointer and hashes and orders as before; two weak pointers that share a cell are equal without a read, so a
comparison never sees one cell in two states.

## Parameters

| Parameter | Description |
|---|---|
| `l`, `r` | the pointers to compare |

## Return value

- (1–3) `true` when equal as above, `false` otherwise.
- (4) The order above.

## Complexity

Constant.

## Exceptions

None.

## Notes

An expired weak pointer is a key, not an identity of the dead object: two objects that lay one after the other at
one address, both gone, leave two expired weak pointers that are equal. A container of unique keys may then hold two
equal keys, each erased by one `erase` of either; nothing is lost. Go's `weak.Pointer`s of two objects never
compare equal, also after both are reclaimed. An ordered multi container (`sorted_multimap`,
`sorted_multiset`) holding weak pointers to one object made with cells of their own is not supported: between the
two cells' expiries, in one cycle's settling, the two keys are out of order for a while. A unique ordered container
and every hash container keep their structure; inside the settling, a lookup or an erase by a weak pointer the
program found expired by itself may miss the entry made with another of the object's cells, and finds it once that
cycle has settled. A key an [expiry_queue](../expiry_queue/README.md) hands out is not affected: the queue hands it out
once every weak pointer of its object has expired.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

struct Session {
    int id;
};

// Run on a thread of its own: no word of the objects stays on main's stack
static void open_sessions(map<weak_ptr<Session>, string>& notes, sorted_set<weak_ptr<Session>>& order,
                          weak_ptr<Session>& first, weak_ptr<Session>& again, tracked_ptr<Session>& kept) {
    tracked_ptr a = make_tracked<Session>(1);
    tracked_ptr b = make_tracked<Session>(2);
    first = a;
    again = a;  // a second weak pointer to the same object, with a cell of its own
    println("{} {} {}", first == again, first == a, first == weak_ptr<Session>(b));
    notes.try_emplace(first, "the first session");
    notes.try_emplace(weak_ptr<Session>(b), "the second session");
    println("{} {}", notes.find(again) != notes.end(), notes.size());
    order.insert(first);
    order.insert(weak_ptr<Session>(b));
    kept = b;
}

int main() {
    map<weak_ptr<Session>, string> notes;  // a plain map keyed by weak pointers
    sorted_set<weak_ptr<Session>> order;
    weak_ptr<Session> first, again;
    tracked_ptr<Session> kept;
    size_t hash_before = 0;
    thread([&] {
        open_sessions(notes, order, first, again, kept);
        hash_before = std::hash<weak_ptr<Session>>{}(first);
    }).join();

    collector::force_collect(true);  // optional, for the demonstration: session 1 is gone
    println("{} {}", first.expired(), bool(first.lock()));
    println("{} {} {}", first == again, first == nullptr, std::hash<weak_ptr<Session>>{}(first) == hash_before);
    println("{} {}", notes.find(first)->second, notes.size());  // still found by its key
    println("{}", notes.erase(again));  // and erased by any weak pointer to the object
    println("{} {}", order.erase(first), order.size());
    println("{}", weak_ptr<Session>(kept) == kept);
}
```

Output:

```text
true true false
true 2
true false
true false true
the first session 2
1
1 1
true
```

## See also

- [expired](expired.md): whether the object is gone
- [expiry_queue](../expiry_queue/README.md): hands out an expired weak pointer of each object it watches
- [weak_map](../weak_map/README.md): a map that keeps no key alive, erased by a published weak pointer too
- [sgcl::weak_ptr\<T\>](README.md)
