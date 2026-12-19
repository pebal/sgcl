[sgcl](../../../README.md) › [concurrent](../../README.md) › [mixin](../README.md)

# sgcl::concurrent::mixin::bounded_queue\<D\>

```cpp
#include <sgcl/concurrent/mixin/bounded_queue.h>   // or <sgcl/concurrent.h>

namespace sgcl::concurrent::mixin {
    template<class D>
    class bounded_queue;
}
```

`sgcl::concurrent::mixin::bounded_queue<D>` is the provider of [family::bounded_queue](../../family/bounded_queue.md),
the queues of a fixed number of cells, the rings: [bounded_queue](../../bounded_queue/README.md), for any number of
producers and consumers, and [spsc_queue](../../spsc_queue/README.md), for one of each. What it gives is what the two
write the same over their own operations: [try_push](try_push.md) of a copy or of a moved value, which is the ring's
`try_emplace` of it, and [empty](empty.md) and [full](full.md), the ring's `size` against zero and against its
`capacity`.

The rest is each ring's own: `try_emplace`, the element made in the cell at the ring's position or `false` when the
ring is full, `capacity`, `size`, `push`, which waits for room, `pop` and `try_pop`. Their bodies differ — a
compare-exchange on a position shared by the producers in a `bounded_queue`, the producer's own word and no
compare-exchange in a `spsc_queue` — and so does who may call them: any thread in the first, the producer alone for
the pushes of the second. Both rings of the module derive it; a ring of the program may too. The class declares the
family in its own `families` line; the provider declares nothing and looks at no family.

## Rules

- **What the class gives.** `D` names itself as the argument
  (`class spsc_queue : public mixin::bounded_queue<spsc_queue<T>>`), declares
  [family::bounded_queue](../../family/bounded_queue.md) in its own line, and gives `value_type`, `try_emplace(value) -> bool`, `size()` and `capacity()`. The provider reaches the class
  through `self()`, a cast of itself to `D`. The provider's default constructor, which every constructor of the class
  runs but a defaulted copy or move (the first object is never one), checks them where the class is complete: a class
  that lacks one is refused at its first object, by the message "sgcl::concurrent::mixin::bounded_queue: the class gives
  no try_emplace(value) -> bool (the contract of family::bounded_queue)", or "… no size() and capacity() …".
- **The class's own method wins.** A ring with its own `try_push`, `empty` or `full` hides the provider's of that
  name, as C++ hides a base's name; the provider's others serve it beside.
- **As the ring's own.** `try_push` is `try_emplace` of the value: in a `bounded_queue` it never waits, wait-free and
  the producer's alone in a `spsc_queue`, `false` when the cell at the ring's position is not free at the moment of
  the look (in a `bounded_queue` also while the pop of that cell a lap before has not ended), and a value left as it
  was on `false`. `empty` and `full` are what `size` and `capacity` say at that moment.
- **A snapshot.** Under concurrent pushes and pops `empty` and `full` may be stale when they return: a consumer takes
  an element with `try_pop`, whose answer is the element itself, and a producer appends with `try_push`, whose
  `false` is the answer, rather than asking first.
- **An empty base.** The provider's default constructor is public, `constexpr` and `noexcept`, its copy constructor
  and assignment protected: it is copied only with its class, never taken by value apart from it.
- **A derived class**, `struct mine : concurrent::spsc_queue<int> {}`, derives the provider through its base and
  inherits the base's line: it is a ring, and `try_push`, `empty` and `full` answer for it.
- **The families it looks at.** None: it calls the class's own members by name, whatever else the class declares.

## How it works

An empty base: a ring keeps its size and layout, three groups of words a cache line apart in a `bounded_queue`, and
its manners, non-copyable and non-movable. The members are inline in the header and call the ring's own
`try_emplace`, `size` and `capacity`, with no virtual call; each is as `noexcept` as what it calls: `try_push` of a
value whose copy or move cannot throw, `empty` and `full` always in the rings of the module. The forms of `try_push`
name `D`'s `value_type` through a template parameter that is `D` itself, so that they are formed at a call, where
the class is complete; they are called as plain functions, `ring.try_push(v)`.

## Template parameters

| Parameter | Description |
|---|---|
| `D` | The ring that derives the provider and names itself as the argument (`class spsc_queue : public mixin::bounded_queue<spsc_queue<T>>`). It declares [family::bounded_queue](../../family/bounded_queue.md) in its own line, and gives `value_type`, `try_emplace`, `size` and `capacity`. |

## Member functions

| Function | Description |
|---|---|
| `(constructor)` | the default constructor, public, `constexpr` and `noexcept`: checks what the class gives |
| `(copy constructor)`, `operator=` | protected: the provider is never taken by value |

#### Capacity

| Function | Description |
|---|---|
| [empty](empty.md) | checks whether the ring holds an element |
| [full](full.md) | checks whether the ring holds as many elements as it has cells |

#### Modifiers

| Function | Description |
|---|---|
| [try_push](try_push.md) | appends a copy or a moved value, or returns `false` when the ring is full |

## Example

A ring of the program over the module's ring, with a count of what it refused: it writes `try_emplace`, `size`
and `capacity`, and the provider gives `try_push`, `empty` and `full` over them.

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

class counted_ring
: public concurrent::mixin::bounded_queue<counted_ring> {
public:
    using families = sgcl::families<concurrent::family::bounded_queue<int>>;
    using value_type = int;
    using size_type = size_t;

    explicit counted_ring(size_t cells) : _ring(cells) {}

    void push(const int& v) { _ring.push(v); }
    int pop() { return _ring.pop(); }
    optional<int> try_pop() { return _ring.try_pop(); }
    bool try_emplace(const int& v) {
        bool in = _ring.try_emplace(v);
        _refused.add(!in);
        return in;
    }
    size_type size() const noexcept { return _ring.size(); }
    size_type capacity() const noexcept { return _ring.capacity(); }
    int64_t refused() const noexcept { return _refused.value(); }

private:
    concurrent::bounded_queue<int> _ring;
    concurrent::counter _refused;
};

int main() {
    counted_ring ring(4);
    int dropped = 0;
    for (int i : range(10)) {
        dropped += !ring.try_push(i);
    }
    println("{} in, {} dropped, full {}, {} refused", ring.size(), dropped, ring.full(), ring.refused());
    while (ring.try_pop()) {
    }
    println("empty {}", ring.empty());
}
```

Output:

```text
4 in, 6 dropped, full true, 6 refused
empty true
```

## See also

- [family::bounded_queue](../../family/bounded_queue.md): the contract, and the form a function takes
- [bounded_queue](../../bounded_queue/README.md), [spsc_queue](../../spsc_queue/README.md): the rings that derive it
- [the mixins of concurrent](../README.md)
