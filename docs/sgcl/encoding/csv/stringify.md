[sgcl](../../README.md) › [encoding](../README.md) › [csv](README.md)

# sgcl::encoding::csv::stringify

```cpp
template<class R>
static expected<string, error> stringify(const R& records);                                // (1)
template<class R>
static expected<string, error> stringify(const R& records, const options& o);              // (2)
template<class R, class T>
static expected<string, error> stringify(const R& records, const mapper_view<T>& view);    // (3)
template<class R, class T>
static expected<string, error> stringify(const R& records, const mapper_view<T>& view,     // (4)
                                         const options& o);
```

The text of the records in one call, what a [writer](../csv-writer/README.md) writes of them; the form of a text that
[save](save.md) is of a file, as [json::stringify](../json/stringify.md) is of JSON. `records` is a range of what
[writer::write](../csv-writer/write.md) takes: values of a type with `describe(field_list&)`
([field_list](../../core/field_list/README.md)), written with a header of their fields' names first; or [rows](../csv-row/README.md) and
ranges of texts, a record each and no header. Each record ends with `'\n'`.

1. The text with Go's settings: fields separated by `','`.
2. The same with the [options](../csv-options.md) `o`: a separator of `';'`, a comment character that a first field
   starting with it is quoted for.
3. The records, values of `T`, through a [view](../../core/mapper_view/README.md) of `T`: a header of the view's
   readable names, then the values of its entries, a computed one by its getter; a field of a record type is its
   view's value form ([as_value](../../core/mapper_view/as_value.md)), and one without is `unsupported_value`.
4. The same with the options `o`.

## Parameters

| Parameter | Description |
|---|---|
| `records` | the records to write |
| `o` | the separator, the comment character and Go's other settings |
| `view` | (3–4) the view the records are written through |

## Return value

The text, empty for no records, or an [error](../error/README.md) where a field has no text: `unsupported_value` with the
path of the field (a container, a record), `/list: a value CSV has no text for`. The error has no place, there
being no text it was read from.

## Complexity

Linear in the size of the text.

## Exceptions

- `length_error` when the text passes the 4 GiB a [string](../../core/string/README.md) holds, measured after each record.
- (2) `invalid_argument` when `o` names a separator or a comment character the format cannot have
  ([options](../csv-options.md)).
- What the program's code that the writing calls throws: `describe`, a field's `to_text`.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

struct city {
    string name;
    int people = 0;

    void describe(field_list& f) {
        f.add("name", name);
        f.add("people", people);
    }
};

int main() {
    vector<city> cities = {{"Oslo", 709037}, {"Bergen, Norway", 291940}};
    print("{}", encoding::csv::stringify(cities).value());

    vector<vector<string>> table = {{"a", "say \"hi\""}, {"b", ""}};
    encoding::csv::options semicolons;
    semicolons.separator = ';';
    print("{}", encoding::csv::stringify(table, semicolons).value());
}
```

Output:

```text
name,people
Oslo,709037
"Bergen, Norway",291940
a;"say ""hi"""
b;
```

Columns of a view, one of them computed:

```cpp
#include <sgcl/core.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

struct order {
    int64_t id = 0;
    string customer;
    double net = 0;
};

int main() {
    auto columns = mapper_view<order>({
        {"id", &order::id},
        {"customer", &order::customer},
        {"gross", [](const order& o) { return o.net * 1.25; }},
    });
    vector<order> orders = {{1, "Ala", 100}, {2, "Ola", 8}};
    print(encoding::csv::stringify(orders, columns).value());
}
```

Output:

```text
id,customer,gross
1,Ala,125
2,Ola,10
```

## See also

- [parse](parse.md): the other direction
- [save](save.md): the records into a file
- [writer](../csv-writer/README.md): records written into a stream
- [sgcl::encoding::csv](README.md)
