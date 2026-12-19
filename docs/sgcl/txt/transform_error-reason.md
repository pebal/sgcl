[sgcl](../README.md) › [txt](README.md) › [transform_error](transform_error/README.md)

# sgcl::txt::transform_error::reason

```cpp
#include <sgcl/txt/transliterate.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    class transform_error {
    public:
        enum class reason : uint8_t {
            rules,
            limit_exceeded
        };
    };
}
```

What a [transform_error](transform_error/README.md) reports, as [why](transform_error/why.md) returns it: a transform
that could not be made, or a text a transform could not finish. Where it is `limit_exceeded`, the text is given no
result at all, never a result with its rest left as it was.

| Value | Description |
|---|---|
| `rules` | an ID that names no transform, or a text of rules that is not one or passes a bound of its reading ([from_rules](transliterator/from_rules.md)): the [offset](transform_error/offset.md) is the byte of the rules where the reading stopped, 0 for an ID |
| `limit_exceeded` | a [transform](transliterator/transform.md) passed one of its bounds — the growth of the text, the work of the call, or rules applied without moving on: the offset is the byte of the text where the run being transformed began, the [message](transform_error/message.md) names the bound |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    auto found = txt::transliterator::find("Klingon-Latin");
    println("{}", found.error().why() == txt::transform_error::reason::rules);
    auto loop = txt::transliterator::from_rules("a > | a;").value();
    println("{}", loop.transform("a").error().why() == txt::transform_error::reason::limit_exceeded);
}
```

Output:

```text
true
true
```

## See also

- [transform_error](transform_error/README.md)
