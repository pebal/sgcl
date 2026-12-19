[sgcl](../../README.md) › [office](../README.md) › [record_batch](README.md)

# sgcl::office::record_batch::rows_as

```cpp
template<class T>
generator<expected<T, error>> rows_as(const mapper<T>& m = mapper<T>()) const;
```

The batch's rows as values of `T`: each entry of `T` filled from the column of its name (a struct column's children
for a described record inside), a null leaving the entry as it is (an `optional` empty). An entry with no column of
its name keeps its default, a column with no entry of its name is passed over; of two columns of one name the last
fills it.

## How it works

The batch's columns are checked once, before the first row, and the type's entries are matched to the columns by
name once a batch (each level's columns sorted by name, a binary search an entry); a row then compares each entry's
name with its column's and reads its value, so its cost is its entries', not the batch's columns'. A value inside a
value (a list's element, a map's value, a record's entry) is filled by a call a level of `T`, 32 levels at most, as
[of](of.md) makes them; a value nested deeper, in a batch read from a file, is refused at the 33rd level. A row of 32
levels takes about 27 KB of a thread's stack in an optimized build (78 KB with assertions), so it reads on a small
thread too. A record of a type described object by object (one with a virtual function) is described into a field
list of about 2 KB, one a level, in managed memory: made at the first row that needs it and reused by every later row
of the call, so a row allocates none.

The program's code the filling runs (a setter, a text type's `from_text`, the `describe` of a type described object
by object) may change the value being filled. An optional whose value is being filled is found holding a value after
each, before the value is filled further; one the code emptied throws `std::logic_error`, and no destroyed value is
filled. An object a pointer leads to is filled where it was made, even when the code has let go of the pointer: what
is filled then is no longer the row's. Before an element is added to its container, and before a map read is put in
place, the walk finds its places again: a map's key made from its text by the program's code (a key type's
`from_text`) is counted with them. Two changes are not seen, so the program's code must not make them: a text type's
`from_text` emptying the optional holding the value it fills (the value is set right after `from_text` returns), and
a change of the value from the operations of a sequence type of the program's own (its `clear()`, its inserts, its
`size()` or iterator), which the walk cannot tell from the library's and std's. A bytes column read into a contiguous
byte type of the program's own is the exception: the walk tells it from the library's and std's by its namespace. It
is set at once by its `resize` and one copy into its `data()`, wherever it lies: after its `resize`, its `data()` and
its `size()`, each counted as the program's code, its places are found again before the copy (below an `optional` the
`resize` may empty it: `std::logic_error`). A `resize` that leaves the container shorter than the column's bytes fails
the row with `type_mismatch`, nothing copied, never a copy past its end. A `vector` of bytes of the library or of std
is copied at once.

## Parameters

| Parameter | Description |
|---|---|
| `m` | the entries' names and how they are set; `T`'s own by default |

## Return value

A generator of values; its last element the [error](../error/README.md) when the batch's columns are corrupt (checked
before the first row) or a value does not fit its entry (`type_mismatch`, a value nested past 32 levels among
them).

## Complexity

Linear in the rows and their entries, whatever the batch's column count.

## Exceptions

- `std::logic_error` when the batch is an empty handle (default-constructed), at the call: no generator is made.
- `std::logic_error` from the generator when the program's code empties an optional whose value is being filled (see
  How it works); the rows before are given.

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

    for (auto& r : batch.rows_as<reading>()) {
        println("{} {} {}", r->station, r->wind.value_or(0), r->hours.size());
    }
}
```

Output:

```text
Oslo 4 2
Rome 0 0
Lima 11 1
```

## See also

- [of](of.md): the other way
- [sgcl::office::record_batch](README.md)
