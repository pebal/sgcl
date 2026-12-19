[sgcl](../../README.md) › [encoding](../README.md) › [yaml](README.md)

# sgcl::encoding::yaml::parse_all

```cpp
static expected<vector<yaml>, error> parse_all(string_view text) noexcept;                      // (1)
static expected<vector<yaml>, error> parse_all(string_view text, const options& o) noexcept;    // (2)
```

Every document of the text, in order: the documents of a stream separated by `---` (a log, a Kubernetes manifest of
several objects); none for a text of nothing but comments.

1. With the default [options](../yaml-options.md).
2. With the options given.

## Parameters

| Parameter | Description |
|---|---|
| `text` | the text |
| `o` | what is accepted |

## Return value

The documents, or the [error](../error/README.md) of the first that is not one, with its line and column, as
[parse](parse.md) gives them; `limit_exceeded` at 1:1 for a text past `max_size`.

## Complexity

Linear in the length of the text. Collections nested to `max_depth` are read on a stack of the parse's own, in memory
it frees when it returns, not on the thread's stack: a thread of 128 KB reads the deepest document the options take,
and a deeper one is `depth_limit`. The first 8 levels' frames lie in the parse's own frame; a document deeper than
that takes, once, room for as many levels as the default limit and the text allow (513 at most, whatever `max_depth`
allows), and past them its arrays of levels grow as a push grows them: a level of flow sequences costs about 500 bytes
at the peak, its node included, and one of block mappings about 490.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto docs =
        encoding::yaml::parse_all("kind: Service\n---\nkind: Deployment\n...\n--- # empty\n");
    for (const auto& d : docs.value()) {
        auto kind = d["kind"];
        println(kind.is_string() ? kind.as_string() : string("(none)"));
    }
}
```

Output:

```text
Service
Deployment
(none)
```

## See also

- [parse](parse.md)
- [sgcl::encoding::yaml](README.md)
