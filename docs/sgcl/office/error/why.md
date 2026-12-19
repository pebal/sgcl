[sgcl](../../README.md) › [office](../README.md) › [error](README.md)

# sgcl::office::error::why

```cpp
reason why() const noexcept;
```

Why the reading or the writing failed, a value of [reason](../error-reason.md).

## Parameters

None.

## Return value

The reason; `reason{}` for a default-constructed error.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/office.h>

using namespace sgcl;

int main() {
    io::buffer out;
    auto w = office::workbook_writer::create(out).value();
    auto bad = w.add_sheet("Q1/Q2");
    println(bad.error().why() == office::error::reason::invalid_argument);
    println(bad.error().message());
}
```

Output:

```text
true
a sheet name with one of []:*?/\ or a control character: "Q1/Q2"
```

## See also

- [error::reason](../error-reason.md)
- [message](message.md)
- [sgcl::office::error](README.md)
