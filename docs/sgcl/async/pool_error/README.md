[sgcl](../../README.md) › [async](../README.md)

# sgcl::async::pool_error

```cpp
#include <sgcl/async/pool.h>   // or <sgcl/async.h>

namespace sgcl::async {
    class pool_error {
    public:
        using families = sgcl::families<sgcl::family::error>;

        enum class reason : uint8_t {
            closed,
            timed_out,
            failed
        };
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

Why a [get](../pool/get.md) of a [pool](../pool/README.md) gave up: the pool was closed, the time given passed, or the
function that makes a resource failed, whose error's text, or exception's, the error keeps for its message. A move of
the `T` the function made that throws may be a failure too, with that exception's `what()` when it is a
`std::exception`.

| Value | Description |
|---|---|
| `closed` | the pool is closed |
| `timed_out` | no resource came in the time given |
| `failed` | the function that makes a resource failed, or a move of the `T` it made threw |

## Rules

- Declares [family::error](../../core/family/error.md), the family of the library's errors: a function over any of them,
  `const req::declares<family::error> auto&`, takes it, and the text they share is the error's own
  [message](message.md).

## Member functions

| Function | Description |
|---|---|
| [(constructor)](pool_error.md) | an error of a reason, with the text of a failure |
| [why](why.md) | the reason |
| [message](message.md) | the text of the error |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | compares two errors |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

struct refused {
    string message() const {
        return "connection refused";
    }
};

int main() {
    async::pool<int> p([]() -> expected<int, refused> { return unexpected(refused()); });
    auto r = p.get().wait();
    println("{} {}", r.error().why() == async::pool_error::reason::failed, r.error().message());
}
```

Output:

```text
true the resource could not be made: connection refused
```

## See also

- [get](../pool/get.md): what gives it
- [family::error](../../core/family/error.md): the family of the library's errors, taken by `const req::declares<family::error> auto&`
