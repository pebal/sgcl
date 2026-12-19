[sgcl](../../README.md) › [txt](../README.md) › [stencil_error](README.md)

# sgcl::txt::stencil_error::file

```cpp
const string& file() const noexcept;
```

The name of the file of a [stencil_set](../stencil_set/README.md) the place is in: of a set's parse, the file whose
source it is in. Empty for a template of its own ([stencil](../stencil/README.md)) and for a render that reached a
limit of [stencil_options](../stencil_options.md).

## Parameters

None.

## Return value

The file's name, or an empty string.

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
    txt::stencil_files files;
    files.insert_or_assign("page.html", "{{ template \"layout.html\" . }}");
    files.insert_or_assign("layout.html", "<main>\n{{ template \"nowhere\" }}</main>");
    auto set = txt::stencil_set::parse(files);
    if (!set) {
        println("{}:{}: {}", set.error().file(), set.error().line(), set.error().message());
    }
    return 0;
}
```

Output:

```text
layout.html:2: no template of that name in the set
```

## See also

- [line](line.md), [column](column.md)
- [sgcl::txt::stencil_error](README.md)
