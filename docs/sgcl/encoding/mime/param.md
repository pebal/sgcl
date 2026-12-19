[sgcl](../../README.md) › [encoding](../README.md) › [mime](README.md)

# sgcl::encoding::mime::params, param

```cpp
slice<const parameter> params() const noexcept;                              // (1)
optional<string> param(string_view name) const noexcept;                     // (2)
optional<string> param(std::same_as<std::nullptr_t> auto) const = delete;    // (3)
```

1. The parameters in their order, each a [parameter](../mime-parameter.md).
2. The value of the parameter of the name, given in any case.
3. Deleted: `nullptr` does not compile, which would otherwise reach the key's view: the keys are text, and a null
   pointer is none.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the parameter's name |

## Return value

- (1) The parameters, a [slice](../../core/slice/README.md) of the buffer they lie in, nothing copied: they live as
  long as any slice of them, after the type is gone; none for the empty type.
- (2) The value, or `nullopt` when the type has no parameter of the name.

## Complexity

- (1) Constant.
- (2) Linear in the parameters.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::mime type("text/html; charset=UTF-8; level=1");
    println("{} {} {}", type.params().size(), *type.param("Charset"), type.param("q").has_value());
}
```

Output:

```text
2 UTF-8 false
```

## See also

- [with_param, without_param](with_param.md)
- [sgcl::encoding::mime](README.md)
