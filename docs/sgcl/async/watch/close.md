[sgcl](../../README.md) › [async](../README.md) › [watch](README.md)

# sgcl::async::watch\<T\>::close

```cpp
void close() const;
```

Ends the sends and the waits: every send and update after it gives `false` and stores nothing, every receiver that has
seen the last value gets `false` from [changed](../watch-receiver/changed.md), and the receivers waiting are woken.
A receiver that has not seen the last value gets it first. The last value stays readable through [load](load.md).

The close is a version of the cell as a send is, put in with the same compare-exchange, so a send that races with it
either lands before it or gives `false`: nothing is stored after a close. A second close does nothing.

## Parameters

None.

## Return value

None.

## Complexity

Constant: one managed object and a compare-exchange; when receivers wait, the close of their round.

## Exceptions

`std::system_error` when the close wakes a waiting task, or stops a task of the library that serves the watch (as
[io::watch_text_files](../../io/watch_text_files.md)'s does), and that starts the scheduler's workers, one of which
cannot be started. The watch is closed all the same: the wake and the stop both run, every task they release is
queued for the workers' next start, and the first error is rethrown after them.

## Notes

In a destructor the collector runs (a member of garbage, a local of an abandoned task), on a watch that dies in the
same sweep, `close()` does nothing and wakes no one: nothing of its state is read ([the rules of
core](../../core/README.md#the-rules), rule 5).

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

async::task<int> changes(async::watch<int>::receiver r) {
    int count = 0;
    while (co_await r.changed()) {
        ++count;
    }
    co_return count;
}

int main() {
    async::watch<int> w;
    async::watch<int>::receiver r = w.subscribe();
    w.send(1);
    w.close();
    println("{}", async::spawn(changes(r)).wait());  // the last value, then the close
    println("{} {}", w.send(2), *w.load());
}
```

Output:

```text
1
false 1
```

## See also

- [closed](closed.md): whether the watch is closed
- [changed](../watch-receiver/changed.md): the wait the close ends
- [sgcl::async::watch\<T\>](README.md)
