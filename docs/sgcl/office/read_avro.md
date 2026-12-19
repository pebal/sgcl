[sgcl](../README.md) › [office](README.md)

# sgcl::office::read_avro\<T\>

```cpp
#include <sgcl/office/avro_file.h>   // or <sgcl/office.h>

namespace sgcl::office {
    template<class T>
    expected<vector<T>, error> read_avro(const string& path, const mapper<T>& m = mapper<T>());
}
```

The records of a container file as values of `T`: [avro_file_reader::open](avro_file_reader/open.md) and its
[read](avro_file_reader/read.md) gathered into a vector, by the writer's schema.

## Parameters

| Parameter | Description |
|---|---|
| `path` | the file |
| `m` | the entries and how they are set; `T`'s own by default |

## Return value

The values, or the first [error](error/README.md) of opening the file or of a block.

## Complexity

Linear in the file and its schema's text; the vector holds every record.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/office.h>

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
    vector<user> users = {{"Ann", 1, nullopt}, {"Bob", 2, "bob@example.com"}};
    office::write_avro("users.avro", users);
    auto read = office::read_avro<user>("users.avro").value();
    for (const auto& u : read) {
        println("{} {}", u.name, u.email.value_or("-"));
    }
}
```

Output:

```text
Ann -
Bob bob@example.com
```

## See also

- [write_avro](write_avro.md)
- [avro_file_reader](avro_file_reader/README.md)
- [sgcl::office](README.md)
