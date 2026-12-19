[sgcl](../README.md) › [txt](README.md)

# sgcl::txt::merge_options

```cpp
#include <sgcl/txt/diff.h>   // or <sgcl/txt.h>

namespace sgcl::txt {
    struct merge_options {
        string base_label = string("base");
        string ours_label = string("ours");
        string theirs_label = string("theirs");
        bool diff3 = false;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

`sgcl::txt::merge_options` is how [merge3](merge3.md) writes its conflicts. The labels stand in the order of
`merge3(base, ours, theirs)`, not in the order of `git merge-file -L ours -L base -L theirs`; three strings in a row
read alike without their names, so they are set by name: `{.ours_label = "HEAD", .theirs_label = "feature"}`.

## Member objects

| Field | Description |
|---|---|
| `base_label` | after `|||||||`, with `diff3`; `base` by default |
| `ours_label` | after `<<<<<<<`; `ours` by default (git writes a branch or `HEAD`) |
| `theirs_label` | after `>>>>>>>`; `theirs` by default |
| `diff3` | conflicts show the base's lines too, `git merge-file --diff3`, and are not narrowed; `false` by default |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    auto m =
        txt::merge3("x\n", "mine\n", "yours\n", {.ours_label = "HEAD", .theirs_label = "feature"});
    print("{}", m.text);
}
```

Output:

```text
<<<<<<< HEAD
mine
=======
yours
>>>>>>> feature
```

Every label, with the base shown:

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    auto m = txt::merge3("x\n", "mine\n", "yours\n",
                         {.base_label = "merge-base", .ours_label = "HEAD",
                          .theirs_label = "feature", .diff3 = true});
    print("{}", m.text);
}
```

Output:

```text
<<<<<<< HEAD
mine
||||||| merge-base
x
=======
yours
>>>>>>> feature
```

## See also

- [merge3](merge3.md)
- [merge_result](merge_result.md)
- [sgcl::txt](README.md)
