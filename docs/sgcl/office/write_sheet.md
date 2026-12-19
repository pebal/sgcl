[sgcl](../README.md) › [office](README.md)

# sgcl::office::write_sheet

```cpp
#include <sgcl/office/sheets.h>   // or <sgcl/office.h>

namespace sgcl::office {
    template<class R>
    expected<void, error> write_sheet(const string& path, const R& rows);                             // (1)
    template<class R, class T>
    expected<void, error> write_sheet(const string& path, const R& rows, const mapper_view<T>& v);    // (2)
}
```

Values of `T` (a vector, a slice, any input range of them) as a workbook file of one sheet, `"Sheet1"`: a row of the
names of `T`'s entries, then a row of each value — [workbook_writer::create](workbook_writer/create.md) of the path
(its ending names the format, XLSX otherwise), [add_sheet](workbook_writer/add_sheet.md),
[write_rows](workbook_writer/write_rows.md), [close](workbook_writer/close.md).

1. Through `T`'s own view: its `describe(field_list&)`.
2. Through the [mapper_view](../core/mapper_view/README.md) given.

## Parameters

| Parameter | Description |
|---|---|
| `path` | the file, made or emptied |
| `rows` | the values |
| `v` | the entries' names and how they are read |

## Return value

Nothing, or the first [error](error/README.md) of the writer.

## Complexity

Linear in the values and their entries.

## Exceptions

`std::logic_error` when the program's code (a getter, a value form, a text type's `to_text`) changes `rows` while
they are written, as [workbook_writer::write_rows](workbook_writer/write_rows.md) says. Its limits hold here too: the
row being written erased from a `list` with another inserted is read on, a destroyed object, and a container given as
a view (a `slice`, a `span`) and grown or shrunk during the call is not seen through the view.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/office.h>

using namespace sgcl;

struct point {
    double x = 0;
    double y = 0;

    void describe(field_list& f) {
        f.add("x", x);
        f.add("y", y);
    }
};

int main() {
    vector<point> points = {{0, 0}, {1.5, 2}, {3, 4.25}};
    println(office::write_sheet("points.xlsx", points).has_value());
    println(office::workbook::open("points.xlsx")->sheet_at(0)->read_all()->size());
}
```

Output:

```text
true
4
```

## See also

- [read_sheet](read_sheet.md)
- [workbook_writer](workbook_writer/README.md)
- [sgcl::office](README.md)
