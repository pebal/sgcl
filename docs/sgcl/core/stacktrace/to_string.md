[sgcl](../../README.md) › [core](../README.md) › [stacktrace](README.md)

# sgcl::stacktrace::to_string

```cpp
string to_string() const;
```

A line per frame: `#i`, the address, the function's name when it is known, ` at file:line` when the image has
debug information (built with `-g`): `#0 0x0000000100003f2c main at /src/app.cpp:12`.

## Parameters

None.

## Return value

The text.

## Complexity

Linear in the frames, and the first reading of each image the frames lie in.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/stacktrace.h>
#include <sgcl/io.h>

using namespace sgcl;

SGCL_NOINLINE stacktrace where() {
    stacktrace t = stacktrace::current();
    return t;
}

int main() {
    print("{}", where().to_string());
}
```

Sample output:

```text
#0 0x0000000100a08bb4 main
#1 0x000000018b4bfe00 start
```

## See also

- [sgcl::stacktrace](README.md)
- [stacktrace_entry](../stacktrace_entry/README.md): the parts one by one
