[sgcl](../../../README.md) › [net](../../README.md) › [mixin](../README.md)

# sgcl::net::mixin::field_map\<D\>

```cpp
#include <sgcl/net/mixin/field_map.h>   // or <sgcl/net.h>

namespace sgcl::net::mixin {
    template<class D>
    class field_map;
}
```

`sgcl::net::mixin::field_map<D>` is the provider of the fields of a message: names to their values, several values
to a name, in the order they came. The class has what its protocol makes its own — `get`, `get_all`,
`contains`, `set`, `add`, `erase`, `size`, `begin` and `end` — since what a value is, which names a field may have
and how a refusal is told differ by protocol: a header's `""` for a field that is not there, metadata's `nullopt`,
a query's limit given as an `expected`. The provider gives what is the same in all of them, [empty](empty.md).

The class declares [family::field_map](../../family/field_map.md) in its own `families` line; the provider declares
nothing. [http::headers](../../http/headers/README.md), [grpc::metadata](../../grpc/metadata/README.md) and
[query_params](../../query_params/README.md) derive it. It is what
Go's `http.Header`, `metadata.MD` and `url.Values` share, there each a map type of its own.

## Rules

- `D` names itself as the argument (`class headers : public net::mixin::field_map<headers>`), declares
  [family::field_map](../../family/field_map.md) in its own line and has `size()`, which the provider calls;
  `empty()` is `noexcept` when `size()` is, as it is in every member.
- The provider has no state and nothing virtual; its default constructor is public, its copy constructor and
  assignment protected, so that nothing takes it by value.
- **The families it looks at.** None: it calls the class's own members by name, whatever else the class declares.

## Template parameters

| Parameter | Description |
|---|---|
| `D` | The map of fields that derives the provider and names itself as the argument. It declares [family::field_map](../../family/field_map.md) in its own line and has `size()`, the number of fields. |

## Member functions

| Function | Description |
|---|---|
| `(constructor)` | public and default; the copy constructor and the assignment protected |

#### Capacity

| Function | Description |
|---|---|
| [empty](empty.md) | checks whether there is no field |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

// Fields of the program: pairs of a name and a value in the order they came, the
// lookups reading the name; empty comes from the provider over size
class tags
: public net::mixin::field_map<tags> {
public:
    using families = sgcl::families<net::family::field_map>;

    optional<string> get(string_view name) const {
        for (const auto& f : _fields) {
            if (f.first == name) {
                return f.second;
            }
        }
        return nullopt;
    }

    bool contains(string_view name) const {
        return get(name).has_value();
    }

    void set(const string& name, const string& value) {
        erase(name);
        add(name, value);
    }

    void add(const string& name, const string& value) {
        _fields.push_back({name, value});
    }

    void erase(string_view name) {
        vector<pair<string, string>> kept;
        for (const auto& f : _fields) {
            if (f.first != name) {
                kept.push_back(f);
            }
        }
        _fields = kept;
    }

    size_t size() const { return _fields.size(); }
    auto begin() const { return _fields.begin(); }
    auto end() const { return _fields.end(); }

private:
    vector<pair<string, string>> _fields;
};

int main() {
    tags t;
    print("{} ", t.empty());
    t.add("lang", "en");
    t.add("lang", "pl");
    t.set("mode", "dark");
    println("{} {} {}", t.empty(), t.size(), t.get("mode").value());
}
```

Output:

```text
true false 3 dark
```

## See also

- [family::field_map](../../family/field_map.md): what `D` declares and has, and what a function over any member takes
- [req::declares](../../../core/req/declares.md): how a function takes a member and a test checks one
- [http::headers](../../http/headers/README.md), [grpc::metadata](../../grpc/metadata/README.md),
  [query_params](../../query_params/README.md): the members
- [the mixins of net](../README.md)
