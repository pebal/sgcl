[sgcl](../README.md) › [core](README.md)

# sgcl::verdict

```cpp
#include <sgcl/core/decision.h>   // or <sgcl/core.h>

namespace sgcl {
    enum class verdict : uint8_t {
        allow,
        deny,
        replace
    };
}
```

The outcome of a hook's [decision](decision/README.md): what the module whose hook it is does with the subject next.
One enumeration for every module, so that a log line, a counter or a rule set reads the outcome of any hook the same
way.

| Value | Description |
|---|---|
| `allow` | the subject goes on as it is (the default) |
| `deny` | the subject is refused; the decision's `reason` and `code` say why and with what |
| `replace` | the subject is replaced: by the decision's `value`, or, for `decision<void>`, by the hook in place |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    decision<void> d = decision<void>::replace();
    println("{}", d.verdict == verdict::replace);
}
```

Output:

```text
true
```

## See also

- [decision](decision/README.md)
