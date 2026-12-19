[sgcl](../README.md) › [core](README.md) › [mapper_error](mapper_error/README.md)

# sgcl::mapper_error::reason

```cpp
#include <sgcl/core/mapper.h>   // not in <sgcl/core.h>; also through <sgcl/encoding.h>

namespace sgcl {
    class mapper_error {
    public:
        enum class reason : uint8_t {
            unknown_field,
            read_only,
            write_only,
            type_mismatch,
            out_of_range,
            refused,
            no_text
        };
    };
}
```

Why a view or a mapper did not read or write an entry, as [why](mapper_error/why.md) returns it.

| Value | Description |
|---|---|
| `unknown_field` | no entry of that name, or an index past the entries; the field is the name, or `#` and the index |
| `read_only` | a set of an entry without a setter |
| `write_only` | a get of an entry without a getter |
| `type_mismatch` | a `V` of another type than the entry's (numbers convert); a text that is no value of the entry's type |
| `out_of_range` | a number the entry's type, or `V`, cannot hold |
| `refused` | the setter returned `false`, or an error whose words are in [detail](mapper_error/detail.md) |
| `no_text` | a text of a container, a variant, or a record without a value form |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/mapper.h>
#include <sgcl/io.h>

using namespace sgcl;

struct item {
    vector<int> sizes;
    int8_t stock = 0;
};

int main() {
    auto m = mapper<item>({
        {"sizes", &item::sizes, &item::sizes},
        {"stock", &item::stock, &item::stock},
    });
    item i;
    println("{}", m.get_text(i, "sizes").error().why() == mapper_error::reason::no_text);
    println("{}", m.set(i, "stock", 500).error().why() == mapper_error::reason::out_of_range);
}
```

Output:

```text
true
true
```

## See also

- [mapper_error](mapper_error/README.md)
