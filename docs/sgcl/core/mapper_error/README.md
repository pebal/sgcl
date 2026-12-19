[sgcl](../../README.md) › [core](../README.md)

# sgcl::mapper_error

```cpp
#include <sgcl/core/mapper.h>   // not in <sgcl/core.h>; also through <sgcl/encoding.h>

namespace sgcl {
    class mapper_error {
    public:
        using families = sgcl::families<family::error>;
    };
}
```

**Requires [box](../box/README.md) outside a stack or a managed object.**

`sgcl::mapper_error` is why a [get](../mapper_view/get.md), a [get_text](../mapper_view/get_text.md), a
[set](../mapper/set.md), a [set_text](../mapper/set_text.md) or a [make](../mapper/make.md) of a view or a mapper did
nothing: the [reason](../mapper_error-reason.md), the entry's name, and the setter's own words when it refused,
in the `expected` those return. A format that reads through a mapper reports a refusal in its own error instead:
`invalid_value` at the entry's path, with the setter's words.

## Rules

- Declares [family::error](../family/error.md), the family of the library's errors: a function over any of them,
  `const req::declares<family::error> auto&`, takes it, and the text they share is the error's own
  [message](message.md).
- A value of three fields, two of them strings: it lives where a string may.

## Member types

| Type | Definition |
|---|---|
| [reason](../mapper_error-reason.md) | why the entry was not read or written, `enum class reason : uint8_t` |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](mapper_error.md) | constructs an error of a reason, an entry's name and words |

#### Observers

| Function | Description |
|---|---|
| [why](why.md) | the reason |
| [field](field.md) | the entry's name |
| [detail](detail.md) | the setter's words |
| [message](message.md) | the entry's name and the reason as a text |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | compares the three fields |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/mapper.h>
#include <sgcl/io.h>

using namespace sgcl;

struct pin {
    string code;
};

int main() {
    auto m = mapper<pin>({
        {"code", [](pin& p, const string& v) { return v.size() == 4 && (p.code = v, true); }},
    });
    pin p;
    for (auto e : {m.set(p, "code", string("12")), m.set(p, "id", 1), m.set_text(p, "code", "x")}) {
        println(e.error().message());
    }
}
```

Output:

```text
code: refused
id: no such entry
code: refused
```

## See also

- [mapper_view](../mapper_view/README.md), [mapper](../mapper/README.md)
- [sgcl::core](../README.md)
- [family::error](../family/error.md): the family of the library's errors, taken by `const req::declares<family::error> auto&`
