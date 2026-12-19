[sgcl](../../README.md) › [office](../README.md) › [error](README.md)

# sgcl::office::error::error

```cpp
error() noexcept;                                                                            // (1)
error(reason why, const string& part, const string& cell, const string& detail) noexcept;    // (2)
```

1. An error of no reason (`reason{}`), no place and no words: its [message](message.md) is `"no error"`.
2. An error of the reason, the part of the package (the block, the message), the cell and the words; each of the
   three may be empty.

The copy and the move are the implicit ones.

## Parameters

| Parameter | Description |
|---|---|
| `why` | the [reason](../error-reason.md) |
| `part` | the part of the package, the block or the message; empty when none |
| `cell` | the cell, `"B17"`; empty when the error is no cell's |
| `detail` | the words; empty: the reason's own words |

## Complexity

Constant (the strings are shared, not copied).

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/office.h>

using namespace sgcl;

int main() {
    office::error none;
    println(none.message());
    using r = office::error::reason;
    office::error e(r::type_mismatch, "Orders", "C4", "a text where amount is a number");
    println(e.message());
    println(office::error(office::error::reason::corrupt, "", "", "").message());
}
```

Output:

```text
no error
Orders C4: a text where amount is a number
corrupt data
```

## See also

- [message](message.md)
- [sgcl::office::error](README.md)
