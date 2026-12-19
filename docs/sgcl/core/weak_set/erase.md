[sgcl](../../README.md) › [core](../README.md) › [weak_set](README.md)

# sgcl::weak_set\<Key\>::erase

```cpp
size_type erase(const key_pointer& object) noexcept;    // (1)
iterator erase(iterator pos) noexcept;                  // (2)
template<class W>
    requires std::same_as<W, weak_type>
size_type erase(const W& key) noexcept;                 // (3)
```

Erases an entry.

1. Erases the entry of `object`, if the set holds it. A null pointer has none.
2. Erases the entry `pos` stands on, and returns the next live object up to the iterator's own bound, `end()`.
   `pos` must stand on an entry, not be [end](end.md).
3. Erases the object the weak pointer `key` names, or named: a weak pointer the program kept, alive
   or expired, such as one an [expiry_queue](../expiry_queue/README.md) hands out. It finds the entry by the
   object's address, which an expired weak pointer keeps ([operator==](../weak_ptr/operator_cmp.md)). A key an expiry_queue hands out finds the entry whichever cell it was made with: the queue hands
   it out once every weak pointer of the object has expired. While the cycle is still settling the object's weak
   pointers, it expires them one by one, and a weak pointer of the program may for a moment differ from the key of
   an entry made with another of the object's cells, in either direction: one the program finds expired by itself
   while the entry's key is not yet expired, or one not yet expired while the entry's key is. The call then finds no
   entry and returns 0; it finds the entry once that cycle has settled. Only a `weak_type` takes this form (a strong
   pointer takes (1)); a null weak pointer has no entry.

## Parameters

| Parameter | Description |
|---|---|
| `object` | the object to erase |
| `pos` | an iterator to the entry to erase |
| `key` | a weak pointer to the object whose entry to erase, alive or expired |

## Return value

- (1), (3) The number of entries erased, 0 or 1. Two objects that lay one after the other at one address, both gone
  and both still in the table, have equal expired keys: each call erases one of their entries.
- (2) An iterator to the next live object after `pos`, or `end()`.

## Complexity

- (1), (3) Constant on average, the erasure of the entries of at most 8 dead objects included.
- (2) Constant on average, the same, plus the dead entries before the next live one, which the iterator passes.

## Exceptions

None.

## Notes

An entry whose object is gone needs no erasure: it is never found, and the calls that change the set erase it once
its key has come ([sweep](sweep.md)). (3) drops it at once, where the program learns of the expiry (a key an
[expiry_queue](../expiry_queue/README.md) hands out), so that [size](size.md) is exact without a sweep.

After its own erasure, every form erases the entries of at most 8 dead objects whose keys have come; the result
counts the program's erasure alone. An object erased while it lives stays watched until it dies, its weak pointer
kept by the set, so that the object, inserted again, is not watched twice: 65 to 68 bytes an object while it
lives, 18 to 24 after its death, the buckets' share ([How it works](README.md#how-it-works)).

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

struct Listener {
    int id;
};

int main() {
    weak_set<Listener> listeners;
    vector<tracked_ptr<Listener>> owned;
    for (int i : range(4)) {
        owned.push_back(make_tracked<Listener>(i));
        listeners.insert(owned.back());
    }

    size_t first = listeners.erase(owned[0]);
    size_t again = listeners.erase(owned[0]);
    println("{} {} {}", first, again, listeners.size());

    for (auto it = listeners.begin(); it != listeners.end();) {
        if ((*it)->id >= 2) {
            it = listeners.erase(it);
        } else {
            ++it;
        }
    }
    println("{} {}", listeners.size(), listeners.contains(owned[1]));
}
```

Output:

```text
1 0 3
1 true
```

## See also

- [sweep](sweep.md): erases the entries whose objects are gone
- [clear](clear.md): erases every entry
- [sgcl::weak_set\<Key\>](README.md)
