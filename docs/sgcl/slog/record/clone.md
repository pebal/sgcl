[sgcl](../../README.md) › [slog](../README.md) › [record](README.md)

# sgcl::slog::record::clone

```cpp
record clone() const;
```

Returns a copy of the record that owns all it holds, to keep after `handle` returns: the message and the keys
copied, the attributes copied with the logger's and the call's joined into one tree, a type described by its fields
made a group of copies of them, a container, a variant or a `json` of the program its two texts (as
[value::text](../value/text.md) and [value::json](../value/json.md) write it), an `encoding::json` given as a value
its text; a text form longer than 4 GiB − 1 is cut to fit, at the start of a code point. The texts are made with the
logger's [options](../options.md)`::redact` looking into the containers and documents, as the record's own values
read: what the clone holds is redacted, and it keeps no list. [memory](../memory/README.md) keeps clones. A clone of
a clone is a clone again.

A handler that keeps a record past its call keeps its clone, as Go's handler keeps `Record.Clone`: the record
`handle` is given is valid for the call only.

## How it works

The copy is managed memory, all of it, counted and freed by the collector when the last record holding it is gone.
It is one managed object that holds a record of about five attributes whole — the message, the attributes, their
keys and the texts of their values; a larger record goes on into managed blocks, each as large as all before it, up
to 64 KB, so the blocks hold at most about twice what the copy takes, and a value larger than half the next block
gets a block of its own, sized to it. Nothing of it is plain memory.

The copy is deep where Go's is not: Go's strings cannot change, so its `Clone` shares them and keeps five attributes
in the record, while here the texts of a record are views of the caller's stack and are copied. A clone of five
attributes is about twice as fast as Go's, with one managed object each
([benchmarks](../benchmarks.md#a-handler-of-the-program)). A handler that only reads the record in the call needs no
clone.

## Parameters

None.

## Return value

The copy: the same time, level, message, source and attributes, in managed memory of its own.

## Complexity

Linear in the size of the record.

## Exceptions

What a value of the program read through its operations throws while it is copied.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/slog.h>

using namespace sgcl;

struct request {
    int id = 0;
    vector<string> tags;

    void describe(field_list& f) {
        f.add("id", id);
        f.add("tags", tags);
    }
};

struct keeper {
    using families = sgcl::families<slog::family::handler>;

    vector<slog::record>* kept;

    void handle(const slog::record& r) const {
        kept->push_back(r.clone());
    }
};

int main() {
    vector<slog::record> kept;
    {
        request req{5, {"a", "b"}};
        slog::logger(keeper{&kept}).info("served", "req", req);
    }
    auto group = (*kept[0].begin()).value();
    println("{} {}", group.text(), group.json());
}
```

Output:

```text
[id=5 tags=[a b]] {"id":5,"tags":["a","b"]}
```

## See also

- [memory](../memory/README.md): a handler that keeps clones
- [sgcl::slog::record](README.md)
