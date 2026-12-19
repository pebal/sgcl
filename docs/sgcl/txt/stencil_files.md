[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::stencil_files

```cpp
#include <sgcl/txt/stencil_set.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    using stencil_files = sorted_map<string, string>;
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

The files of a [stencil_set](stencil_set/README.md) or an [html_stencil_set](html_stencil_set/README.md): a name
(`"layout.html"`, `"mail/welcome.txt"`) to its source. A file's name is what a render names and what a
`{{ template "…" }}` calls it by; a name whose last part (after its last `/`) begins with `_` makes the file's defines
shared. [io::read_text_files](../io/read_text_files.md) reads one from a tree.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::stencil_files files;
    files.insert_or_assign("hello", "Hello, {{ . }}!");
    println("{}", txt::stencil_set::parse(files).value().render("hello", "world").value());
    return 0;
}
```

Output:

```text
Hello, world!
```

## See also

- [stencil_set](stencil_set/README.md), [html_stencil_set](html_stencil_set/README.md)
- [sorted_map](../core/sorted_map/README.md)
- [sgcl::txt](README.md)
