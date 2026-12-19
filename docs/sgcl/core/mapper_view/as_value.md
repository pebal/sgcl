[sgcl](../../README.md) › [core](../README.md) › [mapper_view](README.md)

# sgcl::mapper_view\<T\>::as_value

```cpp
mapper_view as_value() const;
```

Returns a view of the value form alone: no named entries, so a format writes `T` as the one value its unnamed
entry gives wherever this view applies — a relation written as its id at an entry, `{"author", &post::author,
user_view.as_value()}`. A view without a value form gives a view that writes `T` as itself.

## Parameters

None.

## Return value

A new view, sharing the value form's getter with this one.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

struct user {
    int64_t id = 0;
    string name;
};

struct post {
    int64_t id = 0;
    user author;
};

int main() {
    auto user_view = mapper_view<user>({{"id", &user::id}, {"name", &user::name}},
                                       [](const user& u) { return u.id; });
    post p{1, {42, "Ala"}};
    auto full = mapper_view<post>({{"id", &post::id}, {"author", &post::author, user_view}});
    auto as_id = user_view.as_value();
    auto by_id = mapper_view<post>({{"id", &post::id}, {"author", &post::author, as_id}});
    println(encoding::json::stringify(p, full).value());
    println(encoding::json::stringify(p, by_id).value());
}
```

Output:

```text
{"id":1,"author":{"id":42,"name":"Ala"}}
{"id":1,"author":42}
```

## See also

- [mapper_view](mapper_view.md): the value form given with the entries
- [get_text](get_text.md): the value form as a text
- [sgcl::mapper_view](README.md)
