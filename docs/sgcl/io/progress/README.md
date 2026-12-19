[sgcl](../../README.md) › [io](../README.md)

# sgcl::io::progress

```cpp
#include <sgcl/io/progress.h>   // or <sgcl/io.h>

namespace sgcl::io {
    class progress;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::io::progress` is a progress bar on a terminal, Rust's indicatif, Python's tqdm: a label, the bar, the percent,
what is done of the total, the speed and the time left — `unpacking [=====>     ]  42%  12.3 MiB/45.0 MiB  3.1 MiB/s
0:12` — drawn again on one line as the work goes, no more often than its interval. Where the stream is no terminal (a
log, a pipe) nothing is drawn, so a program draws it unconditionally. A total of 0 is one not known (a download without
a length): the count and the speed alone. The counts are changed from any thread or task ([add](add.md), [set](set.md)),
the draw made by whichever call finds the interval passed, the last line by [finish](finish.md).

## Rules

- A handle of one word: the copies are the same bar, which a download's task and the program's loop share, `==` when
  they are. It is a [req::handle](../../core/req/handle.md), so an [atomic](../../core/atomic-handle/README.md) of it
  compares and swaps by identity; one made with nothing holds a bar of no known total, as the default constructor
  makes it.
- `add` and `set` are lock-free and draw only when the interval has passed; a draw is one write of the line.
- Nothing is drawn after `finish`.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](progress.md) | a bar of a total, with its options |
| [add](add.md) | more done |
| [set](set.md) | the count done now |
| [set_total](set_total.md) | the total, once it is known |
| [done](done.md) | the count done |
| [total](total.md) | the total |
| [line](line.md) | the line as it would be drawn now |
| [finish](finish.md) | the last line and a new line |

## Non-member functions

| Function | Description |
|---|---|
| [operator==, operator!=](operator_cmp.md) | checks whether two handles are of the same bar |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    vector<byte> chunk(64 << 10);
    io::progress bar(16 * chunk.size(), {.label = "copy"});
    for (int i : range(16)) {
        bar.add(chunk.size());  // drawn on the standard error when it is a terminal
    }
    bar.finish();
    println("{} of {}", bar.done(), bar.total());
}
```

Output:

```text
1048576 of 1048576
```

## See also

- [progress_options](../progress_options.md)
- [styled](../styled.md): text in colour
