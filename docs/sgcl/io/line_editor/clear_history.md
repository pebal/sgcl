[sgcl](../../README.md) › [io](../README.md) › [line_editor](README.md)

# sgcl::io::line_editor::clear_history

```cpp
void clear_history() noexcept;
```

Empties the history.

## Parameters

None.

## Return value

None.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer keys("");
    io::buffer screen;
    io::line_editor ed(keys, screen);
    ed.add_history("secret");
    ed.clear_history();
    println("{}", ed.history().empty());
}
```

Output:

```text
true
```

## See also

- [history](history.md)
- [sgcl::io::line_editor](README.md)
