[sgcl](../../README.md) › [async](../README.md) › [supervisor_error](README.md)

# sgcl::async::supervisor_error::supervisor_error

```cpp
supervisor_error(const string& child, const string& error, size_t restarts, duration within);
```

Makes the error a [run](../supervisor/run.md) of a supervisor gives when a child ended more often than `restarts`
within `within`: the child's name and the text of its last failure are kept, the number and the period go into its
[message](message.md). A program makes one itself for a supervisor of its own or for a test. The texts are kept as
the strings given: a `string` is shared, a literal or another text is made a `string` once, at the call.

## Parameters

| Parameter | Description |
|---|---|
| `child` | the name of the child that ended too often |
| `error` | the text of its last failure; empty when it ended without one |
| `restarts` | the most restarts the supervisor allowed (`max_restarts`) |
| `within` | the period they were counted in (`within`) |

## Complexity

Constant for texts given as `string`s; linear in the length of a text made a `string` at the call.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    async::supervisor_error e("db", "refused", 3, 5 * second);
    println("{}", e.message());
    println("{}", async::supervisor_error("cache", "", 0, 5 * second).message());
}
```

Output:

```text
the child db ended more than 3 times within 5s: refused
the child cache ended more than 0 times within 5s
```

## See also

- [message](message.md), [child](child.md), [error](error.md)
- [sgcl::async::supervisor_error](README.md)
