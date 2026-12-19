[sgcl](../../README.md) › [async](../README.md) › [promise](README.md)

# sgcl::async::promise\<T\>::result

```cpp
T& result() const;      // (1)
void result() const;    // (2), promise<void>
```

The result of a set promise: the value, or the exception rethrown. On a promise not set yet it waits first, blocking
the calling thread as [wait](wait.md) does; on a set one it returns at once, which makes it the read of the value in
the body of an [on_done](on_done.md) case, or after a wait.

1. Gives the value.
2. `promise<void>`: gives nothing, only rethrows.

## Parameters

None.

## Return value

- (1) A reference to the value in the promise's state: every reader reads the one value, and a lone reader may move
  it out.
- (2) None.

## Complexity

Constant on a set promise; a wait on one not set.

## Exceptions

- What [set_exception](set_exception.md) set, rethrown, every time.
- `std::future_error` with `std::future_errc::broken_promise`, in a destructor the collector runs, on a promise that
  dies in the same sweep (Notes).

## Notes

On a promise not set yet, `result()` blocks the thread: it is not called from a task on a worker, which writes
`co_await p` instead (a debug build asserts). On a set promise it may be called anywhere.

In a destructor the collector runs (a member of garbage, a local of an abandoned task), on a promise that dies in the
same sweep, `result()` throws `std::future_error` with `std::future_errc::broken_promise`: nothing of its state is
read ([the rules of core](../../core/README.md#the-rules), rule 5).

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <exception>
#include <stdexcept>

using namespace sgcl;

int main() {
    async::promise<string> name;
    name.set_value("Ada");
    string& n = name.result();
    println("{} {}", n, &n == &name.result());  // the one value

    async::promise<> failed;
    failed.set_exception(std::make_exception_ptr(std::runtime_error("stopped")));
    try {
        failed.result();
    } catch (const std::runtime_error& e) {
        println("{}", e.what());
    }
}
```

Output:

```text
Ada true
stopped
```

## See also

- [wait, operator co_await](wait.md): waits for the set
- [done](done.md): whether `result()` would wait
- [sgcl::async::promise\<T\>](README.md)
