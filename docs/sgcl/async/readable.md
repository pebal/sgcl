[sgcl](../README.md) › [async](README.md)

# sgcl::async::readable

```cpp
#include <sgcl/async/reactor.h>   // or <sgcl/async.h>

namespace sgcl::async {
    event readable(int fd);
}
```

Returns an [event](event/README.md) set when `fd` can be read without blocking (data, or the end of the stream), or when the
wait is ended with nothing ([cancel_waits](cancel_waits.md), a stop of the reactor). A task writes
`co_await async::readable(fd)` and holds no thread until the data comes; a thread writes `async::readable(fd).wait()`;
a [select](select.md) bounds the wait (`async::readable(fd).on_set(f), async::timeout(1s, g)`) and a
[stop_token](stop_token/README.md) cancels it, since the wait is an event like any other. A wait woken by the event looks at
the descriptor again: the read says whether there is data, and a read that would block waits again.

Under it is the reactor: one thread on the kernel's queue (kqueue on macOS and FreeBSD, epoll on Linux, IOCP to
come), asleep in the kernel until something is ready, which then sets the event: a push on the scheduler for the task
that waits. The thread and the kernel's queue are made by the first wait, and stopped with the
[scheduler](scheduler/stop.md). The registration is one-shot (on kqueue an `EV_ONESHOT` entry), made under the
reactor's lock.
[writable](writable.md) is the same for a write, [exited](exited.md) for the end of a process.

## Parameters

| Parameter | Description |
|---|---|
| `fd` | the descriptor to wait for: a pipe, a socket, a terminal of the program's own |

## Return value

An event, set by the first readiness after the call or by the end of the wait.

## Complexity

Constant: the event made, and the descriptor registered with the kernel, a system call under the reactor's lock;
several waits on one descriptor in one direction share one registration.

## Exceptions

`std::system_error` when the reactor's thread has to be started and cannot be.

## Notes

- A wait is one-shot: the event is set once, for the first readiness after the call; the next wait is a new
  `readable(fd)`. Several waits on one descriptor in one direction share one registration and are set together by
  its first readiness.
- A wait left behind (a select that chose another case, a task that stopped) stays on the registration until the
  descriptor is ready, then fires and is dropped. A wait given up on a descriptor that may stay idle (a read with a
  short deadline in a loop) is ended by setting its event: the reactor drops the set ones at later waits on the
  descriptor, and holds no more than about twice the waits still open.
- The event is readiness, not data, and the end of a wait sets it too: after it `is_set()` is true either way, so the
  code that waited checks the result of its operation, never the event alone. A descriptor the kernel cannot watch
  (a regular file, on kqueue) is set at once, and the read says what is what.
- The event is a handle ([event](event/README.md)): one word, a tracked word, on a stack, in a task, in a managed object; in
  a global or a `std` container, a `box<async::event>`. Its state lives as long as something holds it, the
  reactor's registration included.
- The kernel's queue is made by the first wait; when it cannot be (`kqueue()` failing with the descriptors
  exhausted) that wait ends with nothing, and the next one tries again.
- [scheduler::stop](scheduler/stop.md) stops the reactor too: the waits still registered are ended with nothing
  (their events set), and so is a wait registered while the reactor is stopping; the next wait starts it again.
- A descriptor closed with a wait registered: the kernel drops the registration with the descriptor and nothing would
  signal the wait, and the reactor's record of it would take the waits of the next descriptor with the same number.
  So a program that closes a descriptor it waits on this way calls [cancel_waits](cancel_waits.md) first, and closes
  it only once no other thread may be registering a wait on it: on macOS a close racing the kernel's registration of
  the same number on another thread can stay asleep in the kernel until the reactor's queue is closed, and the
  process cannot end meanwhile.
- The descriptors of the `io` and `net` modules (a file, a socket, a pipe) do not wait this way. Each is registered
  with the kernel once, at a task's first wait in a direction, edge-triggered (kqueue's `EV_CLEAR`, epoll's
  `EPOLLET`), and stays registered until it is closed. A read that would block parks the task in the descriptor's slot,
  one word per direction that the task and the reactor's thread change with compare-exchanges: no system call and no
  lock per wait, and an edge that comes between the call's `EAGAIN` and the park is kept in the word (Go's
  `pollDesc`). Several tasks in one direction wait behind the first, on a list of the slot's under a lock held for a
  few stores (a waiter that leaves on its own walks the list to take itself off: n steps behind n waiters); a thread
  that finds the lock taken tries again for up to about 2 ms, then sleeps until the holder lets go, so a crowd waiting
  on one descriptor takes no processor time while one holds it. An edge wakes every task of its direction at once;
  each tries its call again and those that find nothing wait again, so k tasks on one descriptor cost k wakes an edge
  where one of them can take what came.
- A thread outside the pool that waits for such a descriptor blocks, with kqueue (macOS), in a kernel queue of its
  own, made at the thread's first wait: one descriptor more for each thread that has waited, until the thread ends.
  The threads waiting in one direction are on another list of the slot's, under the same lock, and two of them have
  the descriptor registered, each in its own queue, by edges, which reports an edge that came after the call's
  `EAGAIN`; the others sleep without it. An edge is reported in both queues: the thread whose queue returns it is
  woken, and when both wait, the second is woken too if what came is still unread as its queue looks. So a byte may
  return two waiting threads, the second one's call answers `EAGAIN` and it waits again, and a program that counts
  the wakes of its threads sees it (k threads reading a byte a round: 1.32 wakes a round with two threads, 1.05 with
  four to 48). A thread that waits again on the same descriptor keeps its registration from its last wait, one system
  call a wait, and one that comes back while the other registered thread still waits takes its place again without a
  system call: a reader that reads what came and waits again makes one kernel wait a round, as one thread alone.
  Only the last registered thread to leave the list, with others still waiting, registers the descriptor in the next
  one's queue (when the kernel refuses that registration, it wakes the next one to make it itself), and that thread
  keeps it: none a round with two threads reading, about one round in five with four to 48 (0.22 a round), and then
  one system call more under the slot's lock, and one in the queue of a thread that comes back to find two others
  registered. The second registered thread is a trade, against one registered thread that handed the registration on
  at every leave and took it back: where a reader comes back at once, a round takes 0.63 to 0.85 of the time on the
  mean, the median round 0.70 to 0.94, and 0.72 to 0.96 of the processor time (two to 48 threads; three series at a
  load of 4.5 to 26); where many threads wait and the reader stays away (a pool of threads on one descriptor: 48
  threads, a reader away while the others read 1 to 24 bytes), the mean time a round stays within the measurement's
  spread (0.92 to 1.01), the median round about a tenth longer (1.09 to 1.12 with 4 to 24 bytes away) and the slow
  rounds fewer (the 90th percentile 0.86 to 0.98), while the processor time rises to 1.09 to 1.19 and the system time
  to 1.19 to 1.27 (two series at a load of 4.3 to 10.6), the second registered thread being woken where no reader
  comes back to take the byte. A thread whose queue cannot be made (the descriptors
  exhausted) waits in the slot's word as a task does, for the rest of its life, and so does a thread waiting for a
  descriptor io does not close (a [standard stream](../io/standard_stream/README.md) over a non-blocking one): its
  close may come from outside the library, which the kept registration must not outlive. A thread's wait makes no
  managed object. On Linux and Windows a thread waits in the slot's word: it sleeps in the kernel on
  its own word, and the reactor's thread, asleep in the kernel's queue, wakes it, two wakes by the kernel an edge
  where a task whose worker holds the kernel's queue takes one.
- A close, a deadline or a stop of the reactor wakes the waits without readiness (a stop fails the operation with
  `ECANCELED`): a task through the slot's word, a thread in its own queue by its user event, which the waker sets
  under the slot's lock, one system call a thread waiting. A close releases the descriptor's slot on the reactor
  before the number goes back to the kernel. Every registration is made while the wait holds the descriptor, and a
  thread's wait in its own queue holds it from its start to its end, so a close on another thread meanwhile makes its
  `::close` after it, once the thread is out of the kernel's call, and the operation ends with `io::errc::closed`:
  the limit of a close above is not theirs. A descriptor of the program's given to [io::from_fd](../io/from_fd.md) is
  io's from then on: one non-blocking already waits this way, and a blocking one, or on macOS a non-blocking FIFO,
  waits in its calls and on the blocking pool, never registered. A descriptor the kernel refuses to register, or
  whose number is past the reactor's table (four million), fails the wait with the reason. `readable` and `writable`
  are for everything else; the two ways do not mix on one descriptor number, since the kernel keeps one entry per
  number and filter.
- The reactor's thread is a thread of the program to the collector, like any other.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <unistd.h>

using namespace sgcl;

async::task<char> read_one(int fd) {
    co_await async::readable(fd);  // no thread held until the byte comes
    char c = 0;
    if (::read(fd, &c, 1) != 1) {
        co_return '?';
    }
    co_return c;
}

int main() {
    int fd[2];
    if (::pipe(fd) != 0) {
        return 1;
    }
    auto reader = async::spawn(read_one(fd[0]));
    [[maybe_unused]] auto n = ::write(fd[1], "x", 1);
    println("read {}", reader.wait());
    ::close(fd[0]);
    ::close(fd[1]);
}
```

Output:

```text
read x
```

## See also

- [writable](writable.md): the same for a write
- [cancel_waits](cancel_waits.md): the waits on a descriptor ended before its close
- [exited](exited.md): the end of a child process
- [event](event/README.md): what a wait is
- [select](select.md), [timeout](timeout.md), [stop_token](stop_token/README.md): bounding and cancelling a wait
- [spawn_blocking](spawn_blocking.md): a blocking call on a thread of its own, for what the reactor cannot watch
