[sgcl](../../README.md) › [encoding](../README.md) › [avro](README.md)

# sgcl::encoding::avro::can_read

```cpp
static expected<void, string> can_read(const avro_schema& reader, const avro_schema& writer);
```

Whether data written with `writer` can be read as `reader`: the rules of schema resolution checked on the two
schemas alone, every branch of their types — names, promotions, fields with no default the writer lacks, enum
symbols with no default, union branches. The answer is the decoding's: a writer's field goes to the first reader
field of its name or with it as an alias, two writer fields read into one reader field (one by its name, the other
by an alias) answer no, and so does a reader's default the field's type does not encode.

## How it works

The two schemas are walked as a resolution's plan, made whole: every pair of a writer's and a reader's type the
writer's root reaches is made and checked once (a record's fields mapped, a reader union's branch found by its
index past 16 branches, an enum's symbols by the reader's order past 16). The work is at most 16 steps a byte of
the two texts and 4096, and the plan at most a pair a byte of the texts; two schemas that would pair every type of
one with every type of the other (named types of one unqualified name in unions) stop there, and the answer is no,
`"a resolution of the two schemas past 16 steps a byte of their texts"`. Nothing of the plan is kept after the
call: its lists are plain memory the thread lends to the call and takes back when it returns, so a later call that
needs no more room allocates nothing for them (the thread keeps at most 256 KiB of them, 2 MiB of such scratch in all);
a plan of more than 16 pairs adds an index of its own, freed when the call returns.

## Parameters

| Parameter | Description |
|---|---|
| `reader` | the schema data is read as |
| `writer` | the schema it was written with |

## Return value

Nothing, or the first reason why not, in words.

## Complexity

At most linear in the two texts (16 steps a byte of them and 4096), a step a binary search at most.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

struct user {
    string name;
    int64_t id = 0;
    optional<string> email;

    void describe(field_list& f) {
        f.add("name", name);
        f.add("id", id);
        f.add("email", email);
    }
};

int main() {
    auto schema = encoding::avro_schema::of<user>();

    encoding::avro_schema v2(R"({"type": "record", "name": "user", "fields": [
        {"name": "name", "type": "string"}, {"name": "id", "type": "long"},
        {"name": "age", "type": "int", "default": 0}]})");
    println(encoding::avro::can_read(v2, schema).has_value());
    encoding::avro_schema strict(R"({"type": "record", "name": "user",
                                      "fields": [{"name": "age", "type": "int"}]})");
    println(encoding::avro::can_read(strict, schema).error());
}
```

Output:

```text
true
the reader's field age of user has no default and the writer has no such field
```

## See also

- [decode](decode.md)
- [sgcl::encoding::avro](README.md)
