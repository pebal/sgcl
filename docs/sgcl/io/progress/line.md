[sgcl](../../README.md) › [io](../README.md) › [progress](README.md)

# sgcl::io::progress::line

```cpp
string line(int columns = 0) const noexcept;
```

Returns the line as it would be drawn now, within the columns (the bar's own width by default): the label, the bar (when
it has room for ten columns, up to fifty), the percent, the counts, the speed since the bar was made, the time left at
that speed. For a program that draws the bar itself (a status line, a window).

## Parameters

| Parameter | Description |
|---|---|
| `columns` | the width; 0 for the bar's |

## Return value

The line, without the `\r` and the clearing a draw adds.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::progress bar(4, {.label = "jobs", .bytes = false});
    bar.add(1);
    string s = bar.line(80);
    println("{}", s.as_string_view().find(" 25%  1/4") != std::string_view::npos);
    println("{}", s.as_string_view().substr(0, 9));
}
```

Output:

```text
true
jobs [===
```

## See also

- [finish](finish.md)
- [sgcl::io::progress](README.md)
