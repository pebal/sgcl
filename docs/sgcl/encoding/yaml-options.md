[sgcl](../README.md) › [encoding](README.md) › [yaml](yaml/README.md)

# sgcl::encoding::yaml::options

```cpp
#include <sgcl/encoding/yaml.h>   // or <sgcl/encoding.h>

namespace sgcl::encoding {
    class yaml {
    public:
        struct options {
            uint32_t max_depth = 512;
            size_t max_alias_nodes = size_t(1) << 20;
            bool allow_duplicate_keys = false;
            size_t max_size = size_t(64) << 20;
        };
    };
}
```

`sgcl::encoding::yaml::options` is what [parse](yaml/parse.md) and [parse_all](yaml/parse_all.md) accept. A plain struct:
set the fields that differ and pass it.

## Rules

- `options` is plain data and holds no pointer: it lives anywhere, and a constant of it may be global.

## Member objects

| Object | Description |
|---|---|
| `max_depth` | how deep collections may nest, through aliases too (an alias's node is as deep as it is plus where the alias stands: the depth of what a reader walks and of the text [to_string](yaml/to_string.md) writes of it): `depth_limit` past it; 512 |
| `max_alias_nodes` | the nodes reached through aliases, each alias counting the nodes of its anchor's node, a scalar's text and a tag one node more per 64 bytes, a node one more per 32 levels of the depth it is written at (its indentation), and each node written with a `%TAG` prefix one node per 64 bytes of the prefix: `limit_exceeded` past it, the billion laughs stopped in nodes and in bytes (64 MB of text at the default); 2^20 |
| `allow_duplicate_keys` | a key given twice in one mapping is taken, the last value winning in the first one's place, rather than `duplicate_key`; `false` |
| `max_size` | the text's bytes, given or read from a stream: `limit_exceeded` past it, at the text's start (1:1), or of a stream without a place, no more than `max_size` + 1 bytes of it read; a program raises it to take a larger text; 64 MiB |

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::yaml::options o;
    o.allow_duplicate_keys = true;
    println(encoding::yaml::parse("a: 1\na: 2", o)->operator[]("a").as_int(0));
    println(encoding::yaml::parse("a: 1\na: 2").error().message());
}
```

Output:

```text
2
2:1: a key given twice in a mapping
```

## See also

- [parse](yaml/parse.md)
- [sgcl::encoding::yaml](yaml/README.md)
