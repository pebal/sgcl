[sgcl](../../README.md) › [core](../README.md) › [field_list](../field_list/README.md) › [field](README.md)

# sgcl::field_list::field::pattern

```cpp
field& pattern(const char* regex) noexcept;
```

A string of the field in which the pattern of [txt::regex](../../txt/regex/README.md) is found, anywhere, as JSON
Schema's `pattern` finds it (`^` and `$` for the whole string). The pattern is a literal, compiled when it is first
checked and kept in the thread's cache, found by its text: up to 64 patterns a thread, past them the one used least
recently leaves and is compiled again when it comes back. A pattern txt::regex refuses matches nothing. The constraint
is checked where the value is read by JSON's typed reads ([json::parse\<T\>](../../encoding/json/parse.md),
[json::as\<T\>](../../encoding/json/as.md), the reader's `read<T>`), once the field is read: `invalid_value` at the
value's place, with its path; and over a whole value by [validate](../../encoding/validate.md).
[json_schema::of](../../encoding/json_schema/of.md) writes it into the schema.

## Parameters

| Parameter | Description |
|---|---|
| `regex` | the pattern, a literal |

## Return value

This field, for the next option.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

struct account {
    string login;

    void describe(field_list& f) {
        f.add("login", login).pattern("^[a-z][a-z0-9_]{2,15}$");
    }
};

int main() {
    println(encoding::json::parse<account>(R"({"login": "ala_1"})")->login);
    println(encoding::json::parse<account>(R"({"login": "1ala"})").error().message());
}
```

Output:

```text
ala_1
1:11 /login: not matching the pattern ^[a-z][a-z0-9_]{2,15}$
```

## See also

- [one_of](one_of.md)
- [validate](../../encoding/validate.md)
- [sgcl::field_list::field](README.md)
