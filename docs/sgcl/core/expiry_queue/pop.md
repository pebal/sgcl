[sgcl](../../README.md) › [core](../README.md) › [expiry_queue](README.md)

# sgcl::expiry_queue\<T\>::pop

```cpp
weak_type pop() noexcept;
```

Returns the oldest expired weak pointer not handed out yet, and hands it out; a null weak pointer when none waits. Its
object is dead: no `lock()` of any weak pointer returns it. It equals every other expired weak pointer of the object,
so it erases the entries the program made for the object in the containers keyed by weak pointers, and it erases
nothing else. Its cell is its node's own: the weak pointer holds the node, 16 bytes, and nothing else; the program may
keep it as any weak pointer.

The publication stands before the sweep: a `pop()` while the cycle that published the object sweeps may hand out the
key of an object whose destructor has not run yet.

`pop()`, [drain()](drain.md) and [empty()](empty.md) belong to one thread at a time; [watch()](watch.md) may run
beside them on any threads.

## How it works

The first call after a cycle has published takes the whole list out of the queue's container by one exchange and
keeps it under a pointer of the queue object; each call hands out the first node of it. Nothing is allocated. When
nothing waits, the call is one read of a word.

## Parameters

None.

## Return value

The oldest expired weak pointer not handed out yet, or a null `weak_ptr<T>`.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

struct Session {
    int user;
};

struct Sessions {
    map<weak_ptr<Session>, string> names;  // metadata kept for sessions, by weak pointer
    expiry_queue<Session> gone;

    void attach(const tracked_ptr<Session>& session, const string& name) {
        names.try_emplace(weak_ptr<Session>(session), name);
        gone.watch(session);
    }

    // one read of a word when nothing has expired
    size_t forget_the_gone() {
        size_t erased = 0;
        for (;;) {
            weak_ptr<Session> key = gone.pop();
            if (key == nullptr) {
                return erased;
            }
            erased += names.erase(key);  // the dead key's entry, and no other
        }
    }
};

// Run on a thread of its own: no word of the objects stays on main's stack
static void open_sessions(Sessions& sessions, tracked_ptr<Session>& kept) {
    for (int user : range(1, 6)) {
        tracked_ptr session = make_tracked<Session>(user);
        sessions.attach(session, user == 3 ? "ada" : "guest");
        if (user == 3) {
            kept = session;
        }
    }
}

int main() {
    Sessions sessions;
    tracked_ptr<Session> kept;
    thread([&] { open_sessions(sessions, kept); }).join();
    collector::force_collect(true);  // optional, for the demonstration
    println("{} entries, {} of them dead", sessions.names.size(), sessions.names.size() - 1);
    size_t erased = sessions.forget_the_gone();
    string name = sessions.names.find(weak_ptr<Session>(kept))->second;
    println("{} erased, {} left: {}", erased, sessions.names.size(), name);
}
```

Output:

```text
5 entries, 4 of them dead
4 erased, 1 left: ada
```

## See also

- [drain](drain.md): a function called with each
- [weak_map](../weak_map/README.md): a map that watches its objects in a queue of its own, for metadata that needs no
  function
- [sgcl::expiry_queue\<T\>](README.md)
