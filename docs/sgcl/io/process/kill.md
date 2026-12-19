[sgcl](../../README.md) › [io](../README.md) › [process](README.md)

# sgcl::io::process::kill

```cpp
expected<void, error> kill() const;
```

Ends the process now, Go's `Process.Kill`: [signal](signal.md) with `SIGKILL`, which the process cannot catch.

## Parameters

None.

## Return value

Nothing, or the [error](../error/README.md) of `signal`: `errc::process_done` after the wait or the release.

## Complexity

Constant: one call to the system.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed).

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::command sleeper("sleep", "10");
    sleeper.start();
    sleeper.process.kill();
    auto ran = sleeper.wait();
    println("{}, exit code {}", ran.error().is_exit_status(), sleeper.state->exit_code());
}
```

Output:

```text
true, exit code -1
```

## See also

- [signal](signal.md): any signal
- [command](../command/README.md): `stop`, the kill on a stop token
- [sgcl::io::process](README.md)
