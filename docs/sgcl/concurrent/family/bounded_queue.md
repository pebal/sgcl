[sgcl](../../README.md) › [concurrent](../README.md) › [family](README.md)

# sgcl::concurrent::family::bounded_queue\<T\>

```cpp
#include <sgcl/concurrent/family.h>   // or <sgcl/concurrent.h>

namespace sgcl::concurrent::family {
    template<class T = void>
    struct bounded_queue;  // try_emplace(v), try_push(v), capacity(), full(); implies queue<T>
}
```

The family of the queues of a fixed number of cells, the rings: whatever is a [queue](queue.md) of the module and
also tries a push that fails on a full ring rather than waiting, has a number of cells, and declares the family in
one line. Its members are [bounded_queue](../bounded_queue/README.md), for any number of producers and consumers,
and [spsc_queue](../spsc_queue/README.md), for one of each. The kind `T` is the ring's `value_type`, as in
[queue](queue.md). The family is static: a function over it takes the full class and calls its operations through
its own type.

## Contract

What a function over `req::declares<concurrent::family::bounded_queue<>> auto&` may call, on an object it may
change: every member of [queue](queue.md)'s contract, and these.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `try_emplace(v)` | `try_emplace(const value_type&)`, exactly `bool` | an element made from `v` in the cell at the ring's position, or `false` when the ring is full at the moment of the look | required | constant; in a `bounded_queue`, plus the retries of a lost compare-exchange |
| `try_push(v)` | `try_push(const value_type&)`, exactly `bool` | a copy of `v` appended, or `false` when the ring is full; the value left as it was on `false` | required | as `try_emplace` |
| `capacity()` | `capacity() const`, exactly `size_type` | the number of cells | required | constant |
| `full()` | `full() const`, exactly `bool` | whether every cell held an element at the moment of the look | required | constant |

The contract asks for no `noexcept`; the library's rings make each of them as `noexcept` as the element's copy, or
always for `capacity()` and `full()`.

`push` of a ring waits for room; that is the queue's `push` with the ring's meaning, not a member of its own.

## Implications

`bounded_queue<T>` implies [queue\<T\>](queue.md): a ring is a queue by its one line, and must meet the queue's
contract too. It is implied by nothing.

## Provider

[concurrent::mixin::bounded_queue\<D\>](../mixin/bounded_queue/README.md) gives, over the class's own `try_emplace`,
`size` and `capacity`, [try_push](../mixin/bounded_queue/try_push.md) of a copy and of a moved value,
[empty](../mixin/bounded_queue/empty.md) and [full](../mixin/bounded_queue/full.md), inline: what a call costs is
the class's `try_emplace` or `size`. Both members of the library derive it. It looks at no family and declares
nothing.

## Value

None. Nothing in the library keeps a ring whose type it does not know: an element is pushed and popped one at a
time, and a ring shared by threads has one place, reached by reference.

## The form of a function

- A function over any ring takes the full class, `req::declares<concurrent::family::bounded_queue<>> auto& ring`,
  and calls `ring.try_push(v)`, `ring.full()` and every member of a queue; the class's own member runs, or the
  provider's, a static call, and nothing is made at the call. `const req::declares<…> auto&` where it only asks
  (`capacity()`, `full()`, `size()`, `empty()`).
- A test checks membership with `static_assert(req::declares<T, concurrent::family::bounded_queue<>>)`, and its
  negation for a type outside the family: an unbounded queue of the module, a class of the program with the members
  and no line.

## A class of the program

A class joins by the line, `using families = sgcl::families<concurrent::family::bounded_queue<T>>;`, and the members
of both contracts. It may derive `concurrent::mixin::bounded_queue<D>` and write only `try_emplace`, `size` and
`capacity` beside the queue's own: the provider gives `try_push`, `empty` and `full`. Every function of the form
above, and every function over [queue](queue.md), takes it then. A class derived from a member inherits its line and
is a member too.

## Satisfied by

- [bounded_queue](../bounded_queue/README.md), [spsc_queue](../spsc_queue/README.md), and a class derived from
  either;
- a class with the line and both contracts, with or without the provider.

Not by the unbounded queues ([queue](../queue/README.md), [stack](../stack/README.md),
[priority_queue](../priority_queue/README.md)), which are never full, nor by a class with the same members and no
line.

## Example

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

// Any ring: filled without waiting, then what was left out
void fill(req::declares<concurrent::family::bounded_queue<>> auto& ring) {
    int dropped = 0;
    for (int i : range(10)) {
        dropped += !ring.try_push(i);
    }
    println("{}/{} in, {} dropped, full {}", ring.size(), ring.capacity(), dropped, ring.full());
}

int main() {
    concurrent::bounded_queue<int> shared(3);  // rounded up to 4 cells
    concurrent::spsc_queue<int> pipe(8);
    fill(shared);
    fill(pipe);
    println("{} {}", req::declares<concurrent::spsc_queue<int>, concurrent::family::queue<int>>,
            req::declares<concurrent::queue<int>, concurrent::family::bounded_queue<>>);
}
```

Output:

```text
4/4 in, 6 dropped, full true
8/8 in, 2 dropped, full true
true false
```

A ring of the program: the module's ring, and a count of what it refused. It writes `try_emplace`, `size` and
`capacity`, and the provider gives `try_push`, `empty` and `full` over them:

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

// Any queue: what is in it now, taken without waiting
int drain(req::declares<concurrent::family::queue<>> auto& q) {
    int n = 0;
    while (q.try_pop()) {
        ++n;
    }
    return n;
}

int main() {
    counted_ring mine(2);
    for (int i : range(5)) {
        mine.try_push(i);
    }
    println("full {}, {} refused", mine.full(), mine.refused());
    println("{} drained, empty {}", drain(mine), mine.empty());
}
```

Output:

```text
full true, 3 refused
2 drained, empty true
```

## See also

- [The families of concurrent](README.md)
- [concurrent::mixin::bounded_queue](../mixin/bounded_queue/README.md): the provider, `try_push`, `empty` and `full`
- [queue](queue.md): every queue of the module, which a ring is
- [req::declares](../../core/req/declares.md)
