[sgcl](../../README.md) › [txt](../README.md) › [transform_error](README.md)

# sgcl::txt::transform_error::transform_error

```cpp
transform_error(size_t offset, const string& message) noexcept;                // (1)
transform_error(reason why, size_t offset, const string& message) noexcept;    // (2)
```

Makes the error at byte `offset`, for `message`. The sentence is escaped here, once, as [message](message.md) gives
it: what a terminal or a log would act on and bytes that are not UTF-8 are written as `\xHH`, valid UTF-8 kept; a
sentence with nothing to escape is kept as the same string.

1. Of rules that stopped there: the reason `rules`.
2. Of the reason `why`: what a function of the program's own that passes a transform's failures on, or a test,
   compares with.

## Parameters

| Parameter | Description |
|---|---|
| `why` | the [reason](../transform_error-reason.md) |
| `offset` | the byte, from 0 |
| `message` | why, in words |

## Complexity

Linear in the length of the sentence, read once for what needs escaping: shared, not copied, when nothing does;
made again, escaped, otherwise.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::transform_error e(3, "a rule of my own");
    println("{}: {}", e.offset(), e.message());
    txt::transform_error past(txt::transform_error::reason::limit_exceeded, 0, "too long");
    println("{}", past.why() == txt::transform_error::reason::limit_exceeded);
    return 0;
}
```

Output:

```text
3: a rule of my own
true
```

## See also

- [why](why.md), [offset](offset.md), [message](message.md): what it gives back
- [transform_error](README.md)
