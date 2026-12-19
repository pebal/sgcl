[sgcl](../README.md) › [office](README.md)

# sgcl::office::read_sheet\<T\>

```cpp
#include <sgcl/office/sheets.h>   // or <sgcl/office.h>

namespace sgcl::office {
    template<class T>
    expected<vector<T>, error> read_sheet(const string& path, const mapper<T>& m = mapper<T>());
}
```

The first sheet of a workbook file (XLSX, XLSM or ODS) as values of `T`: [workbook::open](workbook/open.md), the
first [sheet](sheet/README.md), its [rows_as](sheet/rows_as.md) gathered into a vector. The first row holds the
headers, matched to the names of `T`'s entries.

## Parameters

| Parameter | Description |
|---|---|
| `path` | the file |
| `m` | the entries' names and how they are set; `T`'s own by default |

## Return value

The values, or the first [error](error/README.md) of opening the file or of a row.

## Complexity

Linear in the bytes of the workbook's parts read and in the sheet's cells; the vector holds every value.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/office.h>

using namespace sgcl;

struct person {
    string name;
    int age = 0;

    void describe(field_list& f) {
        f.add("name", name);
        f.add("age", age);
    }
};

int main() {
    office::write_sheet("people.ods", vector<person>{{"Ann", 31}, {"Bob", 27}});
    auto people = office::read_sheet<person>("people.ods").value();
    for (const auto& p : people) {
        println("{} {}", p.name, p.age);
    }
}
```

Output:

```text
Ann 31
Bob 27
```

## See also

- [write_sheet](write_sheet.md)
- [sheet::rows_as](sheet/rows_as.md)
- [sgcl::office](README.md)
