[sgcl](../../README.md) › [core](../README.md) › [stacktrace](README.md)

# sgcl::stacktrace::current

```cpp
static stacktrace current(size_t skip = 0, size_t max_depth = 64);
```

The frames of the calling thread, innermost first: frame 0 is the caller of `current()`. `skip` frames are left
out before it, at most `max_depth` are taken (up to 1024; more is taken as 1024). A frame a call became a jump in
(a tail call) is not on the stack and not in the trace.

## How it works

On arm64 the frame records are walked (each frame's record holds the caller's record and the return
address, which every arm64 ABI keeps), inside the thread's stack; elsewhere the system's unwinder
(`_Unwind_Backtrace`), and `CaptureStackBackTrace` on Windows. The addresses are copied into one managed object;
nothing is read from the images until an entry is asked what it is, so a trace costs the walk and one allocation.

## Parameters

| Parameter | Description |
|---|---|
| `skip` | the frames left out, from the innermost |
| `max_depth` | the most frames taken, at most 1024 |

## Return value

The frames; an empty trace when none are taken.

## Complexity

Linear in the frames walked.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/stacktrace.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    stacktrace all = stacktrace::current();
    stacktrace two = stacktrace::current(0, 2);
    println("{} {}", all.size() > 1, two.size());
    println("{}", all[0].description());
}
```

Sample output:

```text
true 2
main
```

## See also

- [to_string](to_string.md)
- [sgcl::stacktrace](README.md)
