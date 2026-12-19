[sgcl](../../README.md) › [core](../README.md)

# sgcl::frame_ptr\<Promise\>

```cpp
#include <sgcl/core/coroutine.h>   // or <sgcl/core.h>

namespace sgcl {
    template<class Promise>
    class frame_ptr;
}
```

`sgcl::frame_ptr<Promise>` is the owner of a coroutine whose promise derives from [managed_frame](../managed_frame.md):
two words, the frame and the coroutine handle. It is move-only and destroys the
coroutine when destroyed, as a `std::unique_ptr` destroys its object; `release()` lets go of the frame without
destroying the coroutine (a task detached). [generator](../generator/README.md) and `async::task` are each a single
`frame_ptr` and forward to it; a coroutine type of your own holds one the same way ([coroutine](../coroutine.md)).

What differs from a `std::coroutine_handle`: the handle is a raw address that keeps nothing alive and is destroyed
by hand; a `frame_ptr` holds the frame, so it lives anywhere and the frame with it, and it destroys the coroutine
once. A coroutine that nobody destroys before its frame is unreachable (it waits on what was dropped with it, it
never started) is destroyed by the collector, as a goroutine blocked forever is not in Go: its locals' destructors
run.

## Rules

- A `frame_ptr` lives anywhere: on a stack, in a managed object, in another frame, in a `std` container, in a global.
  It holds the frame through a [box_ptr](../box_ptr/README.md): on a stack, in a managed object and in a frame as a
  `tracked_ptr` does; in unmanaged memory (a `std` container, `new`, a global) as a [root_ptr](../root_ptr/README.md)
  does, by a cell.
- Held as a `tracked_ptr` holds, it is part of the graph like any pointer: a frame that holds the `frame_ptr` of a
  coroutine whose frame reaches back (a parent awaiting a child, a task kept in an object its own parameters
  reach) is a cycle the collector breaks. Held by a cell in unmanaged memory, it is a root, which is never part of
  such a cycle ([root_ptr](../root_ptr/README.md)): a task in a `std` container that its own frame reaches through
  the program's objects keeps itself. Keep such a `frame_ptr` where its frame does not reach, or let it go (destroy
  it, detach a task) once it is done.
- A coroutine whose frame is unreachable and that nobody destroyed (suspended, never started, or ended and not
  destroyed) is destroyed by the sweep that frees the frame: the destructors of its locals, parameters and promise
  run on a collector's thread, as the destructor of a managed object does, and follow its rule: they read the
  `tracked_ptr`s of the frame only through `if_alive()` ([the rules](../README.md#the-rules), 5). The library's own
  guards do (a mutex's guard unlocks a mutex others hold, and leaves alone one that dies with it).
- The handle it returns is valid while it holds the frame and no longer. The coroutine is destroyed through the
  `frame_ptr`, never through the handle: the `frame_ptr` would destroy it a second time.
- Destroying a `frame_ptr` destroys the coroutine at once, on the calling thread; the frame's memory is reclaimed by
  a later cycle. A coroutine is destroyed once, whichever of its owner, its own end (a task let go of) and the
  collector comes first. In a destructor the collector runs, a `frame_ptr` whose frame dies in the same sweep only
  lets go of it: the collector destroys that coroutine itself.
- No synchronization of its own: a coroutine is resumed or destroyed by one thread at a time, as with a
  `std::coroutine_handle`.

## How it works

The frame is a buffer of the managed heap, from pages of its own whose sweep destroys a coroutine left in them
(below). The `frame_ptr` holds it through a [box_ptr](../box_ptr/README.md), so which way is decided by its own
address whenever one is constructed, a move included: in the managed heap or on the stack of the calling thread, its first word is a pointer the collector
follows, stored with the barrier of a `tracked_ptr`; elsewhere that word names a cell, as a `root_ptr`'s does,
taken in the constructor and given back by the destructor. A `frame_ptr` costs a cell only in unmanaged memory; on
a stack and in managed memory it allocates nothing. A move into unmanaged memory takes a cell, a move out of it
gives one back.

Taking a frame over stores it into the `frame_ptr` first and copies it into the promise's `self` after, so that
the frame is held from the moment it stops being owned as a `unique_ptr`'s object: `self` is a word of the frame
itself, which holds nothing, and a collection that ran between the two stores would otherwise find the frame held
by nothing. Taking a frame over marks its coroutine live in the frame's header; every destruction (`destroy`, the end of a
detached task, the collector's) clears that mark with one atomic operation, and only the one that cleared it
destroys the coroutine, so none waits for another. The sweep that frees a frame whose coroutine is still marked
destroys it first, on the sweeping thread, at the cost of the destructors it runs; a frame whose coroutine was
destroyed costs the sweep one atomic read-modify-write (the claim that finds the mark cleared). Frames that hold
their coroutines to the end, as most do, cost nothing more.

The frame a `frame_ptr` takes over must be the library's: one its promise's `operator new` (that of
[managed_frame](../managed_frame.md)) made on the managed heap. The take-over checks it, one compare of the heap's
range; a frame outside it (a promise whose own `operator new` hides `managed_frame`'s, or an allocation the compiler
elided and put in the caller's stack frame) ends the program with one line on stderr naming the cause, since nothing
of such a frame can be held, traced or destroyed by the collector. The `frame_ptr` keeps its handle in a form the
optimizer cannot follow, so that the library's own coroutine types never have their frames elided.

## Template parameters

| Parameter | Description |
|---|---|
| `Promise` | The promise type of the coroutine; it derives from `managed_frame`. |

## Member types

| Type | Definition |
|---|---|
| `promise_type` | `Promise` |
| `handle_type` | `std::coroutine_handle<Promise>` |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](frame_ptr.md) | constructs an empty `frame_ptr`, or takes a coroutine's frame over |
| `(destructor)` | destroys the coroutine, if any ([destroy](destroy.md)) |
| [operator=](operator_assign.md) | destroys the coroutine held and takes another's over |

#### Observers

| Function | Description |
|---|---|
| [operator bool](operator_bool.md) | checks whether there is a coroutine |
| [handle](handle.md) | the coroutine handle |
| [promise](promise.md) | the coroutine's promise |
| [done](done.md) | checks whether the coroutine is at its final suspend point |

#### Modifiers

| Function | Description |
|---|---|
| [resume](resume.md) | resumes the coroutine |
| [destroy](destroy.md) | destroys the coroutine and lets go of the frame |
| [release](release.md) | lets go of the frame without destroying the coroutine |

## Complexity

Every operation is constant, but what the coroutine runs: `resume()` runs it to its next suspension, `destroy()`
runs the destructors of its locals and promise.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <coroutine>
#include <vector>

using namespace sgcl;

// A coroutine type that is a frame_ptr: each resume is one step
struct steps {
    struct promise_type : managed_frame {
        steps get_return_object() {
            auto h = std::coroutine_handle<promise_type>::from_promise(*this);
            return steps{frame_ptr<promise_type>(h)};
        }
        std::suspend_always initial_suspend() noexcept {
            return {};
        }
        std::suspend_always final_suspend() noexcept {
            return {};
        }
        std::suspend_always yield_value(int) noexcept {
            return {};
        }
        void return_void() noexcept {
        }
        void unhandled_exception() noexcept {
        }
    };
    frame_ptr<promise_type> frame;
};

steps count(string name, int n) {
    for (int i : range(n)) {
        println("{} {}", name, i);
        co_yield i;
    }
}

int main() {
    std::vector<steps> all;  // a std container: the frame_ptr holds its frame by a root
    all.push_back(count("a", 2));
    all.push_back(count("b", 1));
    collector::force_collect(true);  // optional: the parameters survive in the frames
    for (auto& s : all) {
        while (!s.frame.done()) {
            s.frame.resume();
        }
    }
}
```

Output:

```text
a 0
a 1
b 0
```

## See also

- [managed_frame](../managed_frame.md): the base of the promise
- [coroutine](../coroutine.md): how a frame becomes managed
- [root_ptr](../root_ptr/README.md): how the frame is held from unmanaged memory
- [generator](../generator/README.md): a coroutine type built on a `frame_ptr`
