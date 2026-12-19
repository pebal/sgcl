[sgcl](../../README.md) › [encoding](../README.md) › [mime](README.md)

# sgcl::encoding::mime::with_param, without_param

```cpp
mime with_param(string_view name, const string& value) const;            // (1)
mime without_param(string_view name) const noexcept;                     // (2)
mime without_param(std::same_as<std::nullptr_t> auto) const = delete;    // (3)
```

New types; the type itself never changes.

1. With the parameter of the name set to the value: in its place when it is there, at the end when it is not; the
   name lower-cased.
2. Without the parameter of the name, given in any case.
3. Deleted: `nullptr` does not compile, which would otherwise reach the key's view: the keys are text, and a null
   pointer is none.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the parameter's name, a token |
| `value` | its value, any text |

## Return value

The new type.

## Complexity

Linear in the parameters.

## Exceptions

- (1) `invalid_argument` when the name is not a token (empty, or with a space or one of `()<>@,;:\\"/[]?=`).

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::mime type("text/plain; charset=utf-8");
    println(type.with_param("format", "flowed").to_string());
    println(type.with_param("Charset", "us-ascii").to_string());
    println(type.without_param("charset").to_string());
}
```

Output:

```text
text/plain; charset=utf-8; format=flowed
text/plain; charset=us-ascii
text/plain
```

## See also

- [params, param](param.md)
- [sgcl::encoding::mime](README.md)
