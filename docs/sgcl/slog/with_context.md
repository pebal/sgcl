[sgcl](../README.md) › [slog](README.md)

# sgcl::slog::with_context

```cpp
#include <sgcl/slog/logger.h>   // or <sgcl/slog.h>

namespace sgcl::slog {
    template<class... A>
    auto with_context(const A&... kv);
}
```

Sets attributes that every record logged in this task from now on gets, and every task it starts from then on: Java's
MDC, .NET's logging scopes, a Go handler that reads its `context`. A request's id set once at the start of its handler
is in the lines of everything the handler and the tasks it spawns log, whatever logger they log through. It is awaited,
`co_await slog::with_context("request_id", id);`, as a [task_local](../async/task_local/README.md)'s `set` is, and is
one: a child's attributes are the child's, the parent and the siblings keep their own; a second call adds to what the
task has. The pairs are checked by the compiler as a record's are, and rendered once, here.

In a text line they come after the message, before the logger's own [with](logger/with.md) attributes, and at the top
level, outside the logger's groups; a [handler](handler/README.md) of the program gets them first among the record's
attributes. Outside a task nothing is set; a record logged on a plain thread has none.

## How it works

The call copies the pairs into a managed object of the task, renders them into both formats and makes them the
task's value. A record logged in the task looks at that value once. A text or JSON line adds the rendered bytes; a
[handler](handler/README.md) of the program gets a record whose attributes at the top are the task's followed by
the logger's, pointing at the copies the task and the logger already hold: nothing is copied per record, and nothing
is allocated while the task's attributes and the logger's at the top of the tree are seven or fewer (a managed list
past that, left to the collector after the call). Such a record is valid for the call, as every record a handler is
given is. A handler given these records costs about a sixth of Go's handler that reads the attributes from its
`context.Context` ([benchmarks](benchmarks.md#a-handler-of-the-program)).

## Parameters

| Parameter | Description |
|---|---|
| `kv` | the key and value pairs |

## Return value

What `co_await` takes: the set, made at once.

## Complexity

Linear in the attributes, which are copied and rendered; a record pays one look at the task's values, and a record
given to a handler of the program a list of the task's and the logger's attributes at the top of its tree.

## Exceptions

What the copy of a value throws (a type's `to_text`); none for the built-in kinds.

## Notes

The attributes are redacted by the default list ([default_redact](default_redact.md)) when they are rendered, once:
a logger whose [options](options.md)`::redact` is another list writes them again for each of its records, with its
own.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/slog.h>

using namespace sgcl;

async::task<> handle(slog::logger log, int id) {
    co_await slog::with_context("request_id", id);
    log.info("started");
    log.info("done", "status", 200);
}

int main() {
    slog::logger log(slog::options{.out = io::stdout});
    async::spawn(handle(log, 7)).wait();
}
```

Sample output:

```text
time=2026-10-06T16:36:21.214+02:00 level=INFO msg=started request_id=7
time=2026-10-06T16:36:21.214+02:00 level=INFO msg=done request_id=7 status=200
```

## See also

- [logger::with](logger/with.md): attributes of a logger
- [async::task_local](../async/task_local/README.md)
