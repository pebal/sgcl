[sgcl](../../README.md) › [async](../README.md) › [delay_queue](README.md)

# sgcl::async::delay_queue\<T\>::close

```cpp
void close() const;
```

Ends the queue: no insert after it (an insert drops its value and gives the default key). The elements due at the close
are still received, in their order; the elements not yet due are dropped, their destructors run on this thread after
the queue's lock is let go of; then every receive gives `nullopt` at once, and the receivers that wait are woken to
take what is due or nothing. The timer is disarmed. A second `close()` does nothing.

The close is finished whatever the elements' moves do. An element not yet due whose move throws is destroyed in its
slot, under the lock: it is lost, never moved twice, and the others are dropped as before. The timer is disarmed, the
close published and every waiting receiver woken all the same, and then the first such exception is thrown. A `T`
whose move cannot throw (a trivially copyable one, or one with a `noexcept` move) is moved with no such step.

## How it works

Under the queue's lock, one pass over the heap finds the elements not yet due and the room they are moved into is
made first, so that after the close is published only an element's move may fail. Each is then moved out of its slot,
the slots are freed, and one more pass makes the heap again over the due ones. The receivers are woken after the lock,
and the elements dropped are destroyed last, on this thread. The close allocates two lists: the slots of the elements
not yet due, in plain memory sized to them, and the elements moved out of them, a managed list when `T` may hold a
tracked word and plain memory sized to them otherwise (a trivially copyable `T` has nothing to destroy and needs the
first alone); both are let go of before it returns. The managed list is made before the lock, sized to every element
held then (those not yet due are at most that many); when more came meanwhile, the close lets go of the lock, makes a
larger list and finds the elements not yet due again under the next hold.

Each waiting receiver is taken off the list and woken with the lock let go of. A [select](../select.md)'s case is woken
as a channel's close wakes it: one another channel is serving at that moment is waited for, the move of its element;
one of a select still registering its cases is not waited for, but marked and left, and the select looks at the queue
again before it waits and finds it closed. A close that a destructor the collector runs makes on a live queue so never
waits for a select whose next case's push (managed memory) waits, at the memory ceiling, for that very collection.

## Parameters

None.

## Return value

None.

## Complexity

Linear in the elements held: one pass to find those not yet due, each moved out and destroyed, and one to make the
heap again; linear in the receivers that wait, each woken.

## Exceptions

- What the move constructor of `T` throws, the first of the moves that threw: the queue is closed, the element
  whose move threw destroyed, the timer disarmed and every waiting receiver woken before it is thrown.
- `std::system_error` when a wake of a waiting receiver starts the scheduler's workers and one cannot be started
  ([README](../README.md#the-rules), rule 5): it comes after every receiver is woken, and a move's exception, when one
  threw, is thrown in its place.

A destructor of `T` that throws ends the program (`std::terminate`): the elements are dropped on paths that are
`noexcept`.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    async::delay_queue<string> q;
    q.insert("due", 0ms);
    q.insert("later", 1h);
    q.close();
    println("{} {}", q.closed(), q.size());
    println("{}", q.receive().wait());
    println("{}", q.receive().wait());
}
```

Output:

```text
true 1
"due"
nullopt
```

## See also

- [closed](closed.md)
- [sgcl::async::delay_queue\<T\>](README.md)
