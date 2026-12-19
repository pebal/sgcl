[sgcl](../../README.md) › [core](../README.md)

# sgcl::stacktrace_entry

```cpp
#include <sgcl/core/stacktrace.h>   // not in <sgcl/core.h>

namespace sgcl {
    class stacktrace_entry;
}
```

`sgcl::stacktrace_entry` is one frame of a [stacktrace](../stacktrace/README.md), as C++23's
`std::stacktrace_entry`: its address, and what it is — its function, its image, its source file and line — read
from the image the first time asked and kept with the image's index for the process. A plain value of one word,
trivially copyable, kept anywhere.

## How it works

The address is all the entry holds. [description](description.md), [source_file](source_file.md),
[source_line](source_line.md) and [image](image.md) look the address up in the image's index, made on the first
question about the image ([stacktrace: How it works](../stacktrace/README.md#how-it-works)), under one lock; each
answer is a new `string`.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](stacktrace_entry.md) | an empty entry |
| [native_handle](native_handle.md) | the address |
| [operator bool](operator_bool.md) | whether the entry is a frame |
| [description](description.md) | the function's name |
| [source_file](source_file.md) | the source file of the call |
| [source_line](source_line.md) | the line of the call |
| [image](image.md) | the executable or library holding it |

## Non-member functions

| Function | Description |
|---|---|
| [operator==, operator\<=\>](operator_cmp.md) | compare by address |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/stacktrace.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    stacktrace_entry e = stacktrace::current()[0];
    println("{} in {}", e.description(), e.image().empty() ? "?" : "this program");
    println("line {}", e.source_line());
}
```

Sample output:

```text
main in this program
line 0
```

## See also

- [stacktrace](../stacktrace/README.md)
- [README: Classes](../README.md#classes)
