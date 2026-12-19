[sgcl](../../README.md) › [async](../README.md)

# sgcl::async::supervisor_error

```cpp
#include <sgcl/async/supervisor.h>   // or <sgcl/async.h>

namespace sgcl::async {
    class supervisor_error {
    public:
        using families = sgcl::families<sgcl::family::error>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

Why a run of a [supervisor](../supervisor/README.md) gave up: a child ended more often than `max_restarts` within
`within`, OTP's reached intensity. What [run](../supervisor/run.md) gives in `expected<void, supervisor_error>`, after
every child was stopped; a parent supervisor sees it as a failure of the child that ran this one, with the message
as its text.

## Rules

- Declares [family::error](../../core/family/error.md), the family of the library's errors: a function over any of them,
  `const req::declares<family::error> auto&`, takes it, and the text they share is the error's own
  [message](message.md).

## Member functions

| Function | Description |
|---|---|
| [(constructor)](supervisor_error.md) | constructs the error of a child that ended too often; copied freely |
| [message](message.md) | the text: the child, the limit, the period and the last error |
| [child](child.md) | the name of the child that ended too often |
| [error](error.md) | the text of its last failure |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    async::supervisor s({.max_restarts = 0, .on_exit = [](const async::child_exit&) {}});
    s.add("db", []() -> async::task<> { throw runtime_error("refused"); co_return; });
    auto r = s.run().wait();
    println("{} / {}", r.error().child(), r.error().error());
}
```

Output:

```text
db / refused
```

## See also

- [run](../supervisor/run.md): what gives it
- [supervisor_options](../supervisor_options.md): `max_restarts` and `within`
- [family::error](../../core/family/error.md): the family of the library's errors, taken by `const req::declares<family::error> auto&`
