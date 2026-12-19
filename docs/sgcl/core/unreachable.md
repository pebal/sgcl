[sgcl](../README.md) › [core](README.md)

# sgcl::unreachable

```cpp
#include <sgcl/core/utility.h>   // not in <sgcl/core.h>

namespace sgcl {
    [[noreturn]] void unreachable() noexcept;
}
```

Marks a place the program never reaches: the end of a `switch` that covers every enumerator, the branch of a
condition known to be false. Reaching it is undefined behaviour, which the compiler uses to drop the code after it
and the checks before. The standard's `std::unreachable` (C++23) when the standard library has it, the library's
own otherwise, which in a debug build stops the program with the message `sgcl::unreachable: reached`.

## Parameters

None.

## Return value

None: it does not return.

## Complexity

Constant: no code in a release build.

## Exceptions

None.

## Notes

A place that can be reached by input the program does not control is not one for `unreachable`: there an error is
the answer, or an assertion.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/utility.h>
#include <sgcl/io.h>

using namespace sgcl;

enum class shape { circle, square };

int corners(shape s) {
    switch (s) {
        case shape::circle: return 0;
        case shape::square: return 4;
    }
    unreachable();
}

int main() {
    println("{} {}", corners(shape::circle), corners(shape::square));
}
```

Output:

```text
0 4
```

## See also

- [to_underlying](to_underlying.md), [byteswap](byteswap.md): the other functions of `utility.h`
- [sgcl::core](README.md)
