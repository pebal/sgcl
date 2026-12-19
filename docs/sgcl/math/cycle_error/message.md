[sgcl](../../README.md) › [math](../README.md) › [cycle_error](README.md)

# sgcl::math::cycle_error::message

```cpp
string message() const;
```

The cycle as text: `math: the graph has a cycle: a -> b -> a`, the nodes in the order of their edges and the first
again at the end.

The names are the program's input and go in escaped: valid UTF-8 is kept as it is (`"Kraków"`), and what a terminal
or a log would act on — the C0 controls, DEL, the C1 controls, U+2028 and U+2029, the controls of bidirectional
text — and bytes that are not UTF-8 are written as `\xHH`, each byte in two upper-case hex digits (a newline
`\x0A`), so a name cannot break a log line or act on a terminal.

## Parameters

None.

## Return value

The text.

## Complexity

Linear in the cycle.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::graph g;
    g.add("a", {"b"});
    g.add("b", {"a"});
    println("{}", g.order().error().message());

    math::graph h;
    h.add("Kraków", {"step\n2"});
    h.add("step\n2", {"Kraków"});
    println("{}", h.order().error().message());
}
```

Output:

```text
math: the graph has a cycle: b -> a -> b
math: the graph has a cycle: step\x0A2 -> Kraków -> step\x0A2
```

## See also

- [sgcl::math::cycle_error](README.md)
