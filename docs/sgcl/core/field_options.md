[sgcl](../README.md) › [core](README.md)

# sgcl::field_options

```cpp
#include <sgcl/core/mapper.h>   // not in <sgcl/core.h>; also through <sgcl/encoding.h>

namespace sgcl {
    struct field_options {
        bool required = false;
        bool omit_empty = false;
        bool quoted = false;
        bool attribute = false;
        bool text = false;
        vector<string> names;
        string tag;
        uint32_t number = 0;
        bool zigzag = false;
        bool fixed = false;
        bool unpacked = false;
        vector<uint32_t> oneof;
        optional<double> min;
        optional<double> max;
        size_t min_length = 0;
        size_t max_length = SIZE_MAX;
        string pattern;
        vector<string> one_of;
    };
}
```

**Requires [box](box/README.md) outside a stack or a managed object.**

`sgcl::field_options` is the options of an entry of a [mapper_view](mapper_view/README.md) or a
[mapper](mapper/README.md), given last in its braces, by designated initializers:
`{"age", &user::age, &user::age, {.required = true, .min = 0, .max = 150}}`. They are the options of
[field_list::field](field_list-field/README.md) as one struct, under the same names, and each format reads them as it
reads those: an entry of a view is a field of `describe` in everything but where its value comes from.

## Member objects

| Member | Description |
|---|---|
| `required` | reading: an absent key, element, attribute, column or parameter is `missing_field` ([required](field_list-field/required.md)) |
| `omit_empty` | writing: an empty value is passed over ([omit_empty](field_list-field/omit_empty.md)) |
| `quoted` | a number or a boolean written as a string and read from one ([quoted](field_list-field/quoted.md)) |
| `attribute` | XML: the entry is an attribute of the element ([attribute](field_list-field/attribute.md)) |
| `text` | XML: the entry is the element's text ([text](field_list-field/text.md)) |
| `names` | an enum's names, its values from 0 ([names](field_list-field/names.md)); a variant's alternatives' with `tag` |
| `tag` | a variant written as an object with a tag of this key, its alternatives named by `names` ([tagged](field_list-field/tagged.md)) |
| `number` | the entry's number, its key in protobuf and in the CBOR of object graphs ([number](field_list-field/number.md)); 0 none |
| `zigzag` | protobuf: an integer as sint32 or sint64 ([zigzag](field_list-field/zigzag.md)) |
| `fixed` | protobuf: an integer in four or eight bytes ([fixed](field_list-field/fixed.md)) |
| `unpacked` | protobuf: a repeated number a field per element ([unpacked](field_list-field/unpacked.md)) |
| `oneof` | protobuf: an `optional<variant>`'s alternatives' numbers, their names in `names` ([oneof](field_list-field/oneof.md)) |
| `min`, `max` | a number's bounds ([min, max](field_list-field/min.md)) |
| `min_length`, `max_length` | a string's code points, a container's elements ([length](field_list-field/length.md)) |
| `pattern` | a regular expression of [txt::regex](../txt/regex/README.md) found in a string ([pattern](field_list-field/pattern.md)); empty none |
| `one_of` | the strings a string may be ([one_of](field_list-field/one_of.md)) |

The constraints (`min` to `one_of`) are checked where the `field_list::field` ones are: by JSON's typed reads
([parse\<T\>](../encoding/json/parse.md), [as\<T\>](../encoding/json/as.md), the reader's `read<T>`) and by
[validate](../encoding/validate.md); for an entry with a setter, on the value before the setter is given it. The
named entries of a scalar's view, its representations ([mapper_view](mapper_view/README.md)), are not checked: the
typed reads take a representation's value alone, below their first 32 levels as above them, and validate walks a
scalar as a value with no fields.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

enum class level { low, high };

struct alert {
    int64_t count = 0;
    level severity = level::low;
    string note;
};

int main() {
    auto view = mapper_view<alert>({
        {"count", &alert::count, {.quoted = true}},
        {"severity", &alert::severity, {.names = {"low", "high"}}},
        {"note", &alert::note, {.omit_empty = true}},
    });
    println(encoding::json::stringify(alert{12, level::high, ""}, view).value());
}
```

Output:

```text
{"count":"12","severity":"high"}
```

## See also

- [field_list::field](field_list-field/README.md): the same options for `describe`
- [mapper_view](mapper_view/README.md), [mapper](mapper/README.md)
