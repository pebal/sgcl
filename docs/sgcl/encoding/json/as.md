[sgcl](../../README.md) › [encoding](../README.md) › [json](README.md)

# sgcl::encoding::json::as

```cpp
template<class T> expected<T, error> as() const;                                                 // (1)
template<class T> expected<T, error> as(const options& o) const;                                 // (2)
template<class T> expected<T, error> as(const mapper<T>& m) const;                               // (3)
template<class T> expected<T, error> as(const mapper<T>& m, const options& o) const;             // (4)
template<class V, class T> expected<V, error> as(const mapper<T>& m) const;                      // (5)
template<class V, class T> expected<V, error> as(const mapper<T>& m, const options& o) const;    // (6)
```

This value as a program's `T`: a type described by its fields ([field_list](../../core/field_list/README.md)) or any kind a field
may have. It reads the tree as [parse](parse.md)`<T>` reads a text, by the same rules — the members into the
fields by their names, a key no field has skipped, a field that is not there left as it is unless it is
`required()` — for a value that came as a json: a member of a larger document, the answer of a server. It is
Go's `json.Unmarshal` into a struct of a value already decoded.

1. With the default [options](../json-options.md).
2. With `o`: of its members, `max_depth` and `reject_unknown_fields` matter here, the tree being parsed already.
3. Through a [mapper](../../core/mapper/README.md) of `T`, as [parse](parse.md)`(text, m)` reads a text: the mapper's
   writable entries through their setters, a refusal `invalid_value` at the entry's path. An object is read into the
   entries whatever kind `T` is, a pair, a tuple, a fixed array or a container as a record, and any other value as
   `T`'s kind reads it; a map written under a view with no readable entry (a mapper's entries that only set) is
   written as the map and is not read back through that mapper: its keys are no entries, each skipped, and the map
   read is empty. A program that writes such a map gives its view a readable entry, or writes and reads the map's
   type under no view.
4. The same with `o`.
5. A `V` holding `T`s, each read through `m` (taking part when `V` is not `T`).
6. The same with `o`.

## Parameters

| Parameter | Description |
|---|---|
| `o` | what the reading accepts |
| `m` | the mapper the `T`s are read through |

## Return value

The `T`, or an [error](../error/README.md) with the path of the value that failed as a JSON Pointer: `type_mismatch`,
`missing_field`, `unknown_field` (the path of the unknown member), `out_of_range`, and `invalid_value` for a value
a field's constraint refuses ([field_options](../../core/field_options.md): `min` to `one_of`), checked as parse\<T\>
checks them, with the same words, on an entry's value before its setter is given it; a scalar's representation is
not checked, as in parse\<T\>. The error has no place, there
being no text: no line, no column and an offset of 0, and its `message()` is the path and the words,
`/x: expected an integer, found a string`. `depth_limit` for nesting past `max_depth`, and, as
[parse](parse.md#return-value) says, `nesting too deep for the thread's stack (read by calls: the elements of a
vector, a deque or a list of values or of a list of pointers, or a setter's value with none of its own to make)` where
the thread's stack runs low under the levels read by calls. A setter must not change the count of a container being
read: as [parse](parse.md#return-value) says, read by calls the elements read are added after what the setter left in
it, and a vector or a deque of pointers read below the first 32 levels refuses it, `unsupported_value` with `the
program's code changed the count of a container being read (a setter)`. The program's code the reading runs (a
setter, a value form, a `from_text` or a `from_json`, a container's own operations, a constraint's check through a
type's own `to_text` or a program container's count) that empties or changes what holds
a value being read ends the reading with `std::logic_error`, as [parse](parse.md#return-value) says, with the same
limits.

## Complexity

Linear in the size of the value. The first 32 levels are read by calls and the ones below them by a stack of the
reading's own, through a mapper as well (its setters, constraints, views, value forms and representations steps of that
stack), which holds each object a pointer leads to while its fields are read and keeps the way to each level: about
220 bytes a level. `max_depth`'s
512 levels fit on a thread of 128 KB. A set's, a map's and an immutable sequence's elements are made apart and moved in
when the container is read whole; a vector's and a deque's pointers are made null first, each object then made by its
pointer's index. A vector, a deque or a list of values and a list of pointers are read by calls inside the container's
own reading, an element made apart and added whole, and so is what lies below them: about 0.73 KB of the thread's stack
for a record and its vector in an optimized build, so that about 140 records nested through vectors of records fit on a
thread of 128 KB.

## Exceptions

- What the program's code that the reading calls throws: the constructors of `T` and of its fields, `describe`, a
  field's `from_text` or `from_json`.
- `logic_error` when that code empties or changes what holds a value being read (Return value, above).

## Notes

`T` needs a default constructor: the value is made first and its fields read into it.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

struct point {
    int x = 0;
    int y = 0;

    void describe(field_list& f) {
        f.add("x", x);
        f.add("y", y);
    }
};

int main() {
    encoding::json doc = encoding::json::parse(R"({"from": {"x": 1, "y": 2}, "to": {"x": "far"}})");
    auto from = doc["from"].as<point>();
    println("{} {}", from->x, from->y);
    println(doc["to"].as<point>().error().message());
    println(doc.as<vector<encoding::json>>().error().message());
}
```

Output:

```text
1 2
/x: expected an integer, found a string
expected an array, found an object
```

## See also

- [from](from.md): the way back, a program's value as a json
- [parse](parse.md): `parse<T>`, a program's type of a text
- [mapper](../../core/mapper/README.md): a type read through setters
- [sgcl::encoding::json](README.md)
