[sgcl](../../README.md) › [office](../README.md) › [arrow_column](README.md)

# sgcl::office::arrow_column::child_count

```cpp
size_t child_count() const;
```

How many children the column has: a list's one (its items), a struct's fields, a map's one (its entries), a union's
branches, a run-end column's two (the run ends and the values); 0 for the others.

## Parameters

None.

## Return value

The count.

## Complexity

Constant.

## Exceptions

`std::logic_error` when the column is an empty handle (default-constructed).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/office.h>

using namespace sgcl;

struct reading {
    string station;
    double celsius = 0;
    optional<int> wind;
    vector<int> hours;

    void describe(field_list& f) {
        f.add("station", station);
        f.add("celsius", celsius);
        f.add("wind", wind);
        f.add("hours", hours);
    }
};

int main() {
    vector<reading> readings = {{"Oslo", -3.5, 4, {6, 12}}, {"Rome", 14.25, nullopt, {}},
                                {"Lima", 19, 11, {9}}};
    auto batch = office::record_batch::of(readings).value();

    println("{} {}", batch.column("hours")->child_count(), batch.column("celsius")->child_count());
}
```

Output:

```text
1 0
```

## See also

- [child](child.md)
- [sgcl::office::arrow_column](README.md)
