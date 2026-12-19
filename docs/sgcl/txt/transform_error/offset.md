[sgcl](../../README.md) › [txt](../README.md) › [transform_error](README.md)

# sgcl::txt::transform_error::offset

```cpp
size_t offset() const noexcept;
```

The place of the error, by its [reason](../transform_error-reason.md): for `rules`, the byte of the rules where the
reading stopped, 0 for an ID; for `limit_exceeded`, the byte of the text where the run being transformed began — the
start of the run the transform's filter selects (`:: [a] ;`), 0 for a transform without one.

## Parameters

None.

## Return value

The byte.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    auto t = txt::transliterator::from_rules("x > y;\n$v > w;");
    println("{}", t.error().offset());
    auto loop = txt::transliterator::from_rules(":: [a] ;\na > | a;").value();
    println("{}", loop.transform("xyz aa").error().offset());
    return 0;
}
```

Output:

```text
7
4
```

## See also

- [message](message.md)
- [transform_error](README.md)
