[sgcl](../../README.md) › [encoding](../README.md) › [csv](../csv/README.md) › [reader](README.md)

# sgcl::encoding::csv::reader::read\<T\>, async_read\<T\>

```cpp
template<class T>
optional<T> read() const;                                  // (1)
template<class T>
async::task<optional<T>> async_read() const;               // (2)
template<class T>
optional<T> read(const mapper<T>& m) const;                // (3)
template<class T>
async::task<optional<T>> async_read(mapper<T> m) const;    // (4)
```

The next record as a value of `T`, a type with `describe(field_list&)` ([field_list](../../core/field_list/README.md)) and a
default constructor: each field of `T` is set from the column of the header named as the field. The first record is
taken for the header when [read_header](read_header.md) was not called. No [row](../csv-row/README.md) is made: the
fields are set from the text of the record, and the columns of the fields are found once for the type and kept.

- A column no field has is skipped; a field whose column is not there keeps the value `T`'s constructor gave it,
  or, when it is `required()`, the reader stops with `missing_field`.
- A field is what one text holds: a number in JSON's grammar (`12`, `-3.5`, `1e3`), a boolean as Go's
  `strconv.ParseBool` reads it (`1`, `t`, `T`, `TRUE`, `true`, `True`, and `0`, `f`, `F`, `FALSE`, `false`,
  `False`), NaN and the infinities in a floating field as `strconv.ParseFloat` reads them (`NaN`, `+Inf`, `-Inf`,
  what the writer writes, and `inf`, `infinity` with a sign or none and `nan` in either case), a string, an enum with `names` (by the name; an enum without names as a number), a type with
  `to_text`/`from_text`, an optional of one, which an empty field leaves `nullopt`.
- A text that is not a value of its field's type stops the reader with `type_mismatch`, a number past the range of
  its field's type with `out_of_range`, a field of any other kind (a container, a structure) with
  `unsupported_value`; the error has the place of the field and the path of its name, `/age`.
- What a type's own `from_text` returns is assigned into the field straight after it, with no test between them: a
  `from_text` that empties, moves or frees what holds the field's value (the optional it lies in, through state the
  program keeps) has its result assigned to a place that is gone, so it must not do it (DESIGN 1511).

1. Reads on the thread that calls it.
2. The same in a task; on a thread, `r.async_read<T>().wait()`. The task holds the reader's state, not the handle.
3. The record read through a [mapper](../../core/mapper/README.md) of `T`: its writable entries are the columns, by
   their names, set through their setters by the rules above; a setter's refusal stops the reader with
   `invalid_value`, the field's place and the entry's path.
4. (3) in a task, which holds its own `m`.

## Parameters

| Parameter | Description |
|---|---|
| `m` | (3–4) the mapper the record is read through |

## Return value

The value, or `nullopt` at the end of the input or at a mistake, which [last_error()](last_error.md) tells apart.

## Complexity

Linear in the length of the record; the first record of a type, a lookup of each field's name in the header too.

## Exceptions

- (1–4) `std::logic_error` when the handle is empty (default-constructed); (2) and (4) throw it at the call, before
  a task is made.
- (1) What the default constructor of `T` and the read of the stream under the reader throw.
- (2) What the reading throws inside the task comes out of its `co_await`.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

enum class level { low, high };

struct reading {
    string sensor;
    double value = 0;
    bool ok = false;
    level alarm = level::low;
    optional<int> floor;

    void describe(field_list& f) {
        f.add("sensor", sensor).required();
        f.add("value", value);
        f.add("ok", ok);
        f.add("alarm", alarm).names({"low", "high"});
        f.add("floor", floor);
    }
};

int main() {
    encoding::csv::reader r("sensor,place,value,ok,alarm,floor\n"
                            "t1,hall,21.5,true,low,2\n"
                            "t2,roof,-3e1,F,high,\n"
                            "t3,cellar,cold,T,low,0\n");
    while (auto x = r.read<reading>()) {
        println("{} {} {} {} {}", x->sensor, x->value, x->ok, x->alarm == level::high,
                x->floor.has_value());
    }
    println("{}", r.last_error()->message());
}
```

Output:

```text
t1 21.5 true false true
t2 -30 false true false
4:11 /value: "cold" is not a number
```

Through a mapper, a setter of its own:

```cpp
#include <sgcl/core.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

struct price {
    string item;
    int64_t cents = 0;
};

int main() {
    auto rows = mapper<price>({
        {"item", &price::item},
        {"amount", [](price& p, double v) { p.cents = int64_t(v * 100 + 0.5); }},
    });
    encoding::csv::reader r(string("item,amount\npen,2.5\nink,0.75\n"));
    while (auto p = r.read(rows)) {
        println("{} {}", p->item, p->cents);
    }
}
```

Output:

```text
pen 250
ink 75
```

## See also

- [read_header](read_header.md): the header the fields are found by
- [csv::load](../csv/load.md): every record of a file as a value
- [writer::write](../csv-writer/write.md): a value written as a record
- [field_list](../../core/field_list/README.md): how a type describes its fields
- [sgcl::encoding::csv::reader](README.md)
