[sgcl](../README.md) › [io](README.md)

# sgcl::io::overlay

```cpp
#include <sgcl/io/virtual_fs.h>   // or <sgcl/io.h>

namespace sgcl::io {
    fs overlay(const fs& upper, const fs& lower);
}
```

Returns one [file system](fs/README.md) over another: a name is read from the upper one where it has it, from the lower
one otherwise; a directory lists both's entries, the upper's where both have a name; a write goes to the upper one,
which gets the directories on its way made as the lower one has them. The lower one is never written: a name only it has
is removed or renamed with `EROFS`. The assets compiled into a program under the files of its directory, an
installation's defaults under the user's own. An overlay of overlays stacks more. A file server's calls go the same
way: [lstat](fs/lstat.md), [read_link](fs/read_link.md) and [open_file](fs/open_file.md) for reading the upper's where it
has the name, a change of a name only the lower has `EROFS`; [resolve](fs/resolve.md) walks both trees at once, a
component the upper's where it has it. Its [close](fs/close.md) closes both trees and answers the upper's error
first, then the lower's.

## Parameters

| Parameter | Description |
|---|---|
| `upper` | the file system read first and written |
| `lower` | the one under it |

## Return value

The file system.

## Complexity

Constant; a call is one or two calls of the two.

## Exceptions

`std::invalid_argument` when `upper` or `lower` is an empty fs (default-constructed); nothing is made.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::fs defaults = io::memory_fs();
    defaults.write_file("theme", "light").value();
    defaults.write_file("lang", "en").value();
    io::fs user = io::memory_fs();
    user.write_file("theme", "dark").value();
    io::fs settings = io::overlay(user, defaults);
    println("{} {}", settings.read_text("theme").value(), settings.read_text("lang").value());
    settings.write_file("lang", "pl").value();
    println("{} {}", defaults.read_text("lang").value(), user.read_text("lang").value());
}
```

Output:

```text
dark en
en pl
```

## See also

- [fs](fs/README.md): the file system as a value
- [dir_fs](dir_fs.md), [memory_fs](memory_fs.md), [embedded_fs](embedded_fs.md), [overlay](overlay.md)
