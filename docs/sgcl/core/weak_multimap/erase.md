[sgcl](../../README.md) › [core](../README.md) › [weak_multimap](README.md)

# sgcl::weak_multimap\<Key, T\>::erase

```cpp
size_type erase(const key_pointer& object) noexcept;    // (1)
iterator erase(iterator pos) noexcept;                  // (2)
template<class W>
    requires std::same_as<W, weak_type>
size_type erase(const W& key) noexcept;                 // (3)
```

Erases entries and destroys their values at once.

1. Erases every entry of `object`. A null pointer has none.
2. Erases the entry `pos` stands on, and returns the next live entry up to the iterator's own bound: `end()`, or,
   for an iterator of an [equal_range](equal_range.md), the end of that range, once the object's entries are
   passed. So a walk that erases a range stops where the range does, and the entries of the other objects behind
   it are not touched. `pos` must stand on an entry, not be [end](end.md).
3. Erases every entry of the object the weak pointer `key` names, or named: a weak pointer the program kept, alive
   or expired, such as one an [expiry_queue](../expiry_queue/README.md) hands out, by the object's address, which
   an expired weak pointer keeps ([operator==](../weak_ptr/operator_cmp.md)). A key an expiry_queue hands out erases
   every entry of the object, whichever cell each was made with: the queue hands it out once every weak pointer of
   the object has expired. While the cycle is still settling the object's weak pointers, it expires them one by one,
   and a weak pointer of the program may for a moment differ from the keys of entries made with other cells of the
   object, in either direction. One the program finds expired by itself may not yet equal the keys not yet expired;
   one not yet expired equals those keys alone. The call then erases a part of the object's entries, and the rest go
   once that cycle has settled. Only a `weak_type` takes this form (a strong pointer takes (1)); a null weak pointer
   has none. An expired key also erases the entries of an object that lay at the same address before and is gone
   too.

## Parameters

| Parameter | Description |
|---|---|
| `object` | the object whose entries to erase |
| `pos` | an iterator to the entry to erase |
| `key` | a weak pointer to the object whose entries to erase, alive or expired |

## Return value

- (1), (3) The number of entries erased; for (3) inside the settling described above, the part of the object's
  entries it erased.
- (2) An iterator to the next live entry after `pos` up to its bound, or the bound.

## Complexity

- (1), (3) Constant on average, plus linear in the number of the object's entries and in the entries of at most 8
  dead objects, which the call erases after its own.
- (2) Constant on average, plus the entries of at most 8 dead objects, as above, and the dead entries before the
  next live one, which the iterator passes.

## Exceptions

None.

## Notes

An entry whose object is gone needs no erasure: it is never found, and the calls that change the map erase it once
its key has come ([sweep](sweep.md)).

After its own erasure, every form erases the entries of at most 8 dead objects whose keys have come; the result
counts the program's erasure alone. An object whose entries are erased while it lives stays watched until it dies,
its weak pointer kept by the map, so that the object, given an entry again, is not watched twice: 65 to 68 bytes
an object while it lives, 18 to 24 after its death, the buckets' share ([How it works](README.md#how-it-works)).

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

struct Node {
    int id;
};

int main() {
    weak_multimap<Node, string> tags;
    tracked_ptr a = make_tracked<Node>(1);
    tracked_ptr b = make_tracked<Node>(2);
    tags.insert(a, "x");
    tags.insert(a, "y");
    tags.insert(b, "z");
    tags.insert(b, "w");

    size_t erased = tags.erase(a);
    println("{} {}", erased, tags.size());

    for (auto [first, last] = tags.equal_range(b); first != last;) {
        if (first->value == "z") {
            first = tags.erase(first);
        } else {
            ++first;
        }
    }
    println("{} {}", tags.count(b), tags.find(b)->value);
}
```

Output:

```text
2 2
1 w
```

## See also

- [sweep](sweep.md): erases the entries whose objects are gone
- [clear](clear.md): erases every entry
- [sgcl::weak_multimap\<Key, T\>](README.md)
