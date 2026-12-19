[sgcl](../../README.md) › [concurrent](../README.md) › [family](README.md)

# sgcl::concurrent::family::queue\<T\>

```cpp
#include <sgcl/concurrent/family.h>   // or <sgcl/concurrent.h>

namespace sgcl::concurrent::family {
    template<class T = void>
    struct queue;  // push(v), pop() -> value_type, try_pop() -> optional<value_type>, empty(), size()
}
```

The family of the queues shared by any number of threads, their elements moved out by the thread that takes them:
whatever puts an element in with `push`, waits in `pop` for one and returns it, takes one without waiting with
`try_pop`, and declares the family in one line. Its members are the five queues of the module:
[queue](../queue/README.md), the unbounded FIFO, [stack](../stack/README.md), the LIFO,
[priority_queue](../priority_queue/README.md), the least element first, and the two rings,
[bounded_queue](../bounded_queue/README.md) and [spsc_queue](../spsc_queue/README.md). Which element comes out, and
how the structure under it is built, are the member's. The kind `T` is the queue's `value_type`: `queue<int>` holds
for a queue of `int`, `queue<>` for any queue. The family is static: a function over it takes the full class and
calls its operations through its own type.

## Contract

What a function over `req::declares<concurrent::family::queue<>> auto&` may call, on an object it may change.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `value_type`, `size_type` | member types | the element; the type of `size()` | required | — |
| `push(v)` | `push(const value_type&)` | puts a copy of `v` in, and returns once it is there: at once in the unbounded queues, after waiting for room in the rings | required | constant, plus the retries of a lost compare-exchange; logarithmic in a `priority_queue`, under its lock |
| `pop()` | `pop()`, exactly `value_type` | waits for an element, takes it and returns it, moved out on the calling thread | required | as `try_pop` once there is an element; the wait as long as the queue stays empty |
| `try_pop()` | `try_pop()`, exactly `optional<value_type>` | takes an element without waiting, or an empty `optional` when there was none at the moment of its look | required | constant, plus the retries; logarithmic in a `priority_queue` |
| `empty()` | `empty() const`, exactly `bool` | whether the queue held no element at the moment of its look | required | constant |
| `size()` | `size() const`, exactly `size_type` | the number of elements, a snapshot under concurrent modification, exact once the other threads are quiet | required | constant in the rings and the priority queue; linear in the elements in `queue` and `stack` |

The contract asks for no `noexcept`.

`emplace`, `clear` and `push_range` of the unbounded ones, `try_top` of the priority queue, and `capacity`, `full`,
`try_push` and `try_emplace` of the rings ([bounded_queue](bounded_queue.md)) are each class's own, not the
family's.

## Implications

`queue<T>` implies nothing; it is implied by [bounded_queue\<T\>](bounded_queue.md), so a ring is a queue by its
line.

## Provider

None. A list of nodes with two ends, one word to the top of a list, a heap under a lock and a ring of cells share no
body, and every member gives the five operations itself.

## Value

None. Nothing in the library keeps a queue whose type it does not know: an element is pushed and popped one at a
time, and the queues of [async](../../async/README.md) are `concurrent::queue`s by their type.

## The form of a function

- A function over any queue takes the full class, `req::declares<concurrent::family::queue<>> auto& q`, and calls
  `q.push(v)`, `q.pop()` and the rest; the class's own member runs, a static call, and nothing is made at the call.
  The contract is asked of the class without its `const`, and `push` and the pops are not `const`: a `const` queue
  passes the constraint and fails at the call in the body.
- A function over the queues of one element asks for the kind, `req::declares<concurrent::family::queue<int>> auto&`.
- A [spsc_queue](../spsc_queue/README.md) has one producer and one consumer: a function over the family that
  pushes, or pops, from several threads at once must not be given one, and the constraint takes it all the same.
- A test checks membership with `static_assert(req::declares<T, concurrent::family::queue<>>)`, and its negation for
  a type outside the family: one of core's adapters, a class of the program with the members and no line.

## A class of the program

A class joins by the line, `using families = sgcl::families<concurrent::family::queue<T>>;`, `value_type`,
`size_type` and the five members of the contract's shape; no provider is needed. Every function of the form above
takes it then. A class derived from a member inherits its line and is a member too.

## Satisfied by

- [queue](../queue/README.md), [stack](../stack/README.md), [priority_queue](../priority_queue/README.md), and, by
  their line of [bounded_queue](bounded_queue.md), [bounded_queue](../bounded_queue/README.md) and
  [spsc_queue](../spsc_queue/README.md);
- a class with the line and the contract;
- a class derived from one of them.

Not by core's adapters ([queue](../../core/queue/README.md), [stack](../../core/stack/README.md),
[priority_queue](../../core/priority_queue/README.md)), whose `pop` removes the next element, returns nothing and
never waits ([family::container_adapter](../../core/family/container_adapter.md)), nor by a map or a sketch of the
module, nor by a class with the same members and no line.

## Example

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

// Any queue of int: a producer and a consumer through it
int relay(req::declares<concurrent::family::queue<int>> auto& q, int n) {
    thread producer([&] {
        for (int i : range(1, n + 1)) {
            q.push(i);
        }
    });
    int sum = 0;
    for (int i : range(n)) {
        sum += q.pop();  // waits for the next element
    }
    producer.join();
    return sum;
}

int main() {
    concurrent::queue<int> unbounded;
    concurrent::stack<int> lifo;
    concurrent::bounded_queue<int> ring(8);
    concurrent::spsc_queue<int> pipe(4);
    println("{} {} {} {}", relay(unbounded, 100), relay(lifo, 100), relay(ring, 100), relay(pipe, 100));
    println("{} {}", req::declares<concurrent::queue<int>, concurrent::family::queue<long>>,
            req::declares<queue<int>, concurrent::family::queue<>>);
}
```

Output:

```text
5050 5050 5050 5050
false false
```

A queue of the program, with the line and the contract and no provider, and a class derived from a member:

```cpp
#include <sgcl/concurrent.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

// The program's queue: the module's queue, and a count of what went through it
class counted_queue {
public:
    using families = sgcl::families<concurrent::family::queue<int>>;
    using value_type = int;
    using size_type = size_t;

    void push(const int& v) {
        _q.push(v);
        _pushed.add();
    }
    int pop() { return _q.pop(); }
    optional<int> try_pop() { return _q.try_pop(); }
    bool empty() const noexcept { return _q.empty(); }
    size_type size() const noexcept { return _q.size(); }
    int64_t pushed() const noexcept { return _pushed.value(); }

private:
    concurrent::queue<int> _q;
    concurrent::counter _pushed;
};

// A class derived from a member inherits its line
struct jobs : concurrent::stack<int> {};

// Any queue: what is in it now, taken without waiting
int drain(req::declares<concurrent::family::queue<>> auto& q) {
    int n = 0;
    while (q.try_pop()) {
        ++n;
    }
    return n;
}

int main() {
    counted_queue mine;
    jobs pending;
    for (int i : range(3)) {
        mine.push(i);
        pending.push(i);
    }
    println("{} {}, {} pushed", drain(mine), drain(pending), mine.pushed());
}
```

Output:

```text
3 3, 3 pushed
```

## See also

- [The families of concurrent](README.md)
- [bounded_queue](bounded_queue.md): the rings among the queues
- [family::container_adapter](../../core/family/container_adapter.md): core's adapters, a family of their own
- [req::declares](../../core/req/declares.md)
