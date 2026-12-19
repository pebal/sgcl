[sgcl](../README.md) › [core](README.md)

# sgcl::buggify

```cpp
namespace sgcl {
    bool buggify(fault f = fault::user,
                 source_location where = source_location::current()) noexcept;
}
```

Returns whether the running simulation ([sgcl::sim](../sim/README.md)) injects the fault here: a point that
may fail on purpose, FoundationDB's BUGGIFY, around a failure the real system can produce (a short read, a refused
connect, an error the program must handle), so that the path that handles it runs in the simulation as often as the
seeds ask. False outside a run; in the library every program links (without the simulation) a constant false, the
branch it guards not compiled at all. The library's own points are of the classes of [fault](fault.md); a program's
are `fault::user`.

## How it works

In the simulation's variant (`sgcl_sim`) the call is one relaxed load while no run is in progress. During a run, the
point's site is its file, line and column; a site is live in a run on a draw of the seed (`options::site_activation`,
decided once), and a live site fires on a draw for each hit (`options::site_rate`), the class on for the run and the
calling task's machine. The id of a fault that fired, `<class>@<file>:<line>#<hit>`, goes into the trace and the
failure, and is what [options](../sim/options.md)`::allow` and the shrinking work on. Only the run's own thread
decides: a call from another thread is false.

## Parameters

| Parameter | Description |
|---|---|
| `f` | the class of the fault; `fault::user` by default |
| `where` | the point's place in the source; the caller's by default |

## Return value

`true` when the fault is to be injected here.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/buggify.h>
#include <sgcl/io.h>

using namespace sgcl;

int read_config(int attempts) {
    if (buggify()) {   // the program's own point: never true without a simulation
        return -1;
    }
    return attempts;
}

int main() {
    println("{}", read_config(3));
}
```

Output:

```text
3
```

## See also

- [buggify_value](buggify_value.md), [fault](fault.md)
- [sgcl::sim](../sim/README.md)
