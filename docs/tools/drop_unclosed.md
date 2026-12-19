# The drop check

RULES section 7 asks of every object that holds a resource that a test drops it without `close()`, collects it with
`force_collect(true)` and counts its descriptors and tasks. Two pieces do it for the whole library at once (DESIGN
1275). `tools/drop_unclosed.py` reads the public headers and lists every type that holds a resource, and every function
that hands out a channel fed by what the library started for it, with its kind. The test program `tests_drop` holds
one table, a row per listed name, and runs each row in three cases. The script's `--check` keeps the table complete: a
type that enters the library with `close()` or a stop, or a function returning a channel, enters the list by itself,
and the check fails until the table has its row.

The build does not run the script. The ctest `drop_unclosed_test` runs the script's test and the tree's `--check`,
and the ctest `tests_drop` runs the program. An author meets `--check` before the review: [the progress
check](progress_check.md) runs it over the worktree whenever the package's diff touches a header under `sgcl/`, a
file under `tests/drop/` or this script, each problem a finding (DESIGN 1615).

## What it lists

The script reads every header under `sgcl/` without compiling it, comments, literals and preprocessor lines blanked,
and lists four kinds, three of public classes and one of public functions:

| Kind | What is listed |
|---|---|
| `close` | With a public `close()` or `async_close()`: its own, one brought in by a using-declaration, or one of a base. Bases are followed by name to a depth of 6, `detail` bases and providers included (a compress writer's `close()` comes from a `detail` base, a pacer's `cancel()` from its provider) |
| `stop` | Without one, but with a public member that ends what the object runs, taking no parameter: `stop()`, `cancel()`, `shutdown()` or `join()`. A static one, a deleted one and a `stop()` that returns a stop token are not counted |
| `opens` | One of the handles of the script's table `OPENS_WITHOUT_CLOSE`, which open a resource with none of those members, each with its resource: `async::task`, `async::generator`, `async::supervisor`, `async::task_group`, `io::file_lock`, `io::process` and `net::http::client` |
| `channel` | A public function, free or a public member of a public class, whose declared result names an `async::channel`, `receive_channel` or `send_channel`, an `expected` of one included: the channel is fed by a task, a timer or a system resource the library started for it (`io::watch`'s watch, `io::size_changes`' wait for the signal, `async::tick`'s timer, a server's queue of events), which the program lets go of by closing the channel or by the stop it passed. Overloads are one row. Not listed: the functions of the channel's own header, `sgcl/async/channel.h`, and the methods of the script's table `CHANNEL_OF_A_ROW`, which hand out a channel their object holds, so that the object's own row drops it: `net::grpc::client_call::requests` and `responses` |

A public class lies in a header outside a directory `detail/` and outside a namespace `detail` or `mixin`. It is
declared at namespace scope, or as a public member class of a public class. The families' interface values are left
out: `io::reader`, `io::writer`, `io::closer`, `io::seeker`, `io::reader_at`, `io::writer_at`, `io::stream`,
`io::random_source`, `io::file_system`, `io::fs` and `slog::handler`. Their `close()` closes their object, and the
object's own row covers it.

The list is one name a line: its name without `sgcl::`, its kind, and the header and line of its class or function. A
count goes to stderr. On the tree of 4b36da61a it gives 180 names:

```text
async::broadcast                                 close  sgcl/async/broadcast.h:89
async::channel                                   close  sgcl/async/channel.h:1979
async::debounce                                  stop   sgcl/async/debounce.h:102
...
thread                                           stop   sgcl/core/thread.h:68
drop_unclosed: 180 types and functions (close 158, stop 8, opens 7, channel 7)
```

## Running it

```sh
python3 -I tools/drop_unclosed.py                     # the list
python3 -I tools/drop_unclosed.py --check             # the list against tests/drop/table.cpp
python3 -I tools/drop_unclosed.py --json list.json    # the list as JSON as well
python3 -I tools/drop_unclosed.py --check --root TREE --table TABLE
```

`--root` reads the headers of another tree, and `--table` another table (by default `tests/drop/table.cpp` of the
tree). A run takes 3.3 to 4.2 s of one core's CPU time over the whole tree, nearly all of it reading the headers;
under a load average of 40 to 55 its wall time was from 3.5 to 4.6 s.

`--check` prints a line `drop_unclosed: <problem>: <type>: <where>` for each problem, then the number of types and of
problems. A problem is:

- `no row`: a listed type with no row in the table, named with its header, line and kind.
- `stale row`: a row whose type the list no longer has.
- `two rows`: two `DROP_ROW`s, or two `DROP_NO_ROW`s, of one type. A `DROP_ROW` and a `DROP_NO_ROW` of one type are
  the two sides of an `#if` (a partner only some builds have) and count as one row.
- `stale entry`: a name of `OPENS_WITHOUT_CLOSE` that no header declares any more, or a name of `CHANNEL_OF_A_ROW`
  that no header declares as a function returning a channel, or whose object's row is not listed, so that the
  tables of the script cannot outlive what they name.

A table without the row of `io::file`, with a second row of `io::pty` and a row of a type `io::gone` gives:

```text
drop_unclosed: no row: io::file: sgcl/io/file.h:174 (close)
drop_unclosed: stale row: io::gone: table line 286: no public type of that name with close() or a stop, nor a function returning a channel
drop_unclosed: two rows: io::pty: table lines 202, 203
drop_unclosed: 180 types listed, 3 problems
```

| Exit status | Meaning |
|---|---|
| 0 | The list was printed, or `--check` found no problem |
| 1 | `--check` found a problem; a table that cannot be read ends with Python's traceback and the same status |
| 2 | A bad call: an option the script does not know, or one without its argument |

## The program

`tests_drop` (the sources of `tests/drop/`) is built and run as every test program is:

```sh
cmake --build build-rel -j 8 --target tests_drop
./build-rel/tests/tests_drop --gtest_brief=1
./build-rel/tests/tests_drop --gtest_filter='DropUnclosed_io_file.*'
```

Its table, `tests/drop/table.cpp`, holds a row per listed name in the order of the names: `DROP_ROW` with the maker of
the smallest live object of the type that holds its resource (for a function, the channel it returns), and the partners it needs (a listener a client
connects to, a server for a client, a directory), or `DROP_NO_ROW` with the reason no live object of the type can be
made in a test. The row of `thread` is one: a thread dropped while joinable ends the program. The two rows of the
PKCS #11 module and session are rows only where the build has the test token, and no-rows elsewhere. Each row is a
suite `DropUnclosed_<type>`, its name's `::` written `_`, with three tests:

| Test | Where the object is |
|---|---|
| `Dropped` | A local of the case's frame, dropped as the frame returns |
| `Garbage` | Held by a managed object of the program's, which becomes garbage |
| `Cycle` | Held as in `Garbage`, and the object's callback holds that managed object back: the cycle of RULES 11.10. A maker that cannot make the path back gives its reason in the row, and the case runs as garbage, saying so in its output; one that gives none fails |

A no-row is a skipped test `NoRow` with its reason.

Each case runs on a thread of its own. The row's partners are made first, and the case runs once as a warm-up, so
that what the runtime and the partners make once for the process stands in the count before. The counts are then
taken until they have not changed for 1.5 s, for at most 5 s, and the case runs: the warm-up's object ends after it
(an idle connection's expiry at 300 ms, a dial's deadline at 1 s), and two looks a millisecond apart took the count
before in the middle of that. After it the harness clears the stack and calls
`force_collect(true)` every few milliseconds until each count is back at or below its count before, within the hang
net (30 s, longer under a sanitizer). It counts, against the count before:

- the process's open descriptors (`/dev/fd`), less those a partner opened for the case (a peer's socket the
  partner closes at its end);
- the process's threads, less the blocking pool's idle ones and the collector's helper threads, which it starts
  once its heap has grown and keeps (two started in a case of `net::grpc::watch_health`, which made no thread of its
  own);
- the timers still armed in the runtime's heaps: not cancelled by their owner, not weak on an object gone, and not
  signalling a channel already closed (a select's timeout case that ends before its time closes its channel, and its
  timer stays in the heap until its time or the heap's next sweep: the timer task of `net::mdns::responder` left one
  for longer than the net in each case before the count left it out);
- the live objects of every type, from the collector's statistics.

Left out of the types are the runtime's own objects whose number moves without a leak: the nodes of the lock-free
queues of the scheduler and of the stop sources, which a queue lets go of at its next use; a stop source's entry of a
child that is gone, taken off at the source's next child; a timer its owner cancelled, which stays in its heap until
the heap's next sweep (an armed timer is counted as a timer), and what the timers in the heaps hold, counted in the
heaps before and after the case (a test counter of the runtime's), as many more as they hold more and never more: the
weak cell of each weak timer's owner, and for each timer signalling a closed channel (a select's timeout case ended
before its time) that channel and the node its waiter left in the channel's queue. A type of those passes while what
lives of it, less what the timers hold, is no more than before, so a timer alive in the process does not hide a
weak cell or a signal channel the case kept. The weak cells are allowed never fewer than before: a weak timer counts
its owner's cell whether the owner lives or not, and the cell of an owner that lives on (a partner's connection, whose
descriptor keeps its cell for its timers) stays when the timer leaves its heap, fired at its time or swept after a
cancel; counted as fewer held, it charged the case a cell it never made (`net::imap::client`'s one `detail::WeakCell
+1` in a whole run, DESIGN 1516). Then a block of root cells, made once; http's body blocks, at
most 16 a worker; and the harness's own closures. A row's partner that keeps an object for each connection it
accepted names its type once per connection the case makes (`partner_keeps`), and one object of that type is
allowed per entry: the LDAP row's test server keeps one `net::detail::SocketConn`, and a second one, the client's own,
would show.

A case that still leaves a count when the net has passed fails, naming every count with its count before and the
types whose live objects grew:

```text
net::s3::client dropped without close() (Dropped), collected, left: descriptors 87 (before 87), threads 33 (before 33), timers 15 (before 18), live objects grown:
    sgcl::v1::async::detail::ChannelState<sgcl::v1::async::detail::ChannelState<void>::Signal>::Waiter +6
    sgcl::v1::async::detail::SelectState +6
    sgcl::v1::concurrent::queue<sgcl::v1::tracked_ptr<sgcl::v1::async::detail::ChannelState<sgcl::v1::async::detail::ChannelState<void>::Signal>::Waiter>>::Node +6
```

That failure was the fixture's, not the library's: the row's partner, an object store of the test's, ran its
lifecycle tick every 200 ms in the middle of the count. The partner now keeps the default interval.

Every case prints its time and how long its counts took to come back, so that a case passing near the net is seen:

```text
[drop] net::http::client Dropped: 2105 ms, counts waited 301 ms
```

A case that has not returned a minute after the net is a hang: the program writes
`[drop] HANG: <type>, case <case>, phase "<phase>" has not returned within <n> s: aborting` to stderr and ends with
`abort()`, since the stuck thread may hold what every later case needs.

The program's exit status is that of a test program: 0 when every case passes, 1 when one fails.

The whole table, 537 cases, took 21 min 50 s in Release on a machine shared with other builds (load 3.5 to 9). About
9 min of it are the 94 marked cases, each in a process of its own and counted over a window of at least 2 s (below);
the slowest row, `net::grpc::client_call`, takes 9 s a case.

## How a finding is accepted or marked

A finding is not accepted by a baseline or a mark in the source: a row whose case leaves something is marked in the
table, with the cases it shows in and what each leaves, and the program passes. The package that brought the harness
fixed none of the rows it found (DESIGN 1275). The marks:

- `.known`, `.known_modes`: a defect of the library, a promise of the type's page broken, named with its place
  (`file:line`), until a package fixes it.
- `.alive`, `.alive_modes`: an object the library's model keeps, no defect, citing the type's page where it says so.
  A server the program serves by `async_serve` runs until `close()`, as a started task the program let go of runs to
  its end (RULES 3.10). A client whose task, which the library starts on the reactor, holds its state until `close()`
  is kept as a goroutine blocked in a read keeps a Go client (DESIGN 1238).
- `.undecided`, `.undecided_modes`: a row whose type's page says nothing of a drop, neither a promise broken nor a
  model stated; the kind is the coordinator's to decide.

Every mark carries `.left`, what each of its cases leaves, in the form the harness prints: the counts above their
count before, then every type whose live objects grew, its name without `sgcl::v1::` and libc++'s `std::__1::`, or
`nothing`. The counts are recorded, in `tests/drop/left.h`: with `SGCL_DROP_RECORD_LEFT` set in the environment a
marked case ignores its mark, waits 5 s (the seconds of `SGCL_DROP_RECORD_WAIT` instead, 1 to 600: a recording past
the net shows whether what the row leaves changes inside it) and fails printing what it leaves, in that form, and
`tests/drop/write_left.py` writes `left.h` from one such recording or more:

```sh
SGCL_DROP_RECORD_LEFT=1 ./build-rel/tests/tests_drop --gtest_filter='<the marked rows>' > record1.log
python3 -I tests/drop/write_left.py record1.log record2.log
```

A recorded line reads:

```text
io::watch Dropped: the mark gives no counts for this case (row.left); it leaves: "descriptors +14; async::detail::ChannelState<async::detail::ChannelState<void>::Signal>::Waiter +2; async::detail::ChannelState<io::watch_event> +1; async::detail::ChannelState<io::watch_event>::Slot [][] +1; async::detail::ChannelState<void> +2; async::detail::IoWait +1; async::detail::SelectState +1; async::detail::StopState +1; concurrent::queue<tracked_ptr<async::detail::ChannelState<async::detail::ChannelState<void>::Signal>::Waiter>>::Node +2; detail::FrameWord [][] +1; detail::StringSlot<> +1"
```

A marked case counts what it leaves as its steady counts, before and after: each count's and each type's most
frequent value over the last 20 looks, each look after a collection and at least 100 ms after the one before, so
that the window spans 2 s. The tasks of what a marked row leaves go round their loops: a keep-alive timer fires and
is armed again, a select's waiters come and go. One look sees a phase of that, the most frequent value the parked
state. The mark gives each name the range its recordings saw (`+n`, or `+lo..hi` where they differ). The verdict holds
the descriptors and every type of the row's own state to that range both ways; the threads and the timers only from
above, since a keep-alive fired and armed again or a blocking job's thread moves them down for a while (but for a
row whose resource is a timer, `.timers_are_its_resource`, `async::tick` today, whose timers are held both ways); and
the runtime's own machinery a task's loop goes through not at all, though the mark lists it, named type by type: a
select's state, a channel's waiters and slot buffers, a signal channel's state (`ChannelState<void>`), the lock-free
queues' nodes, a frame's words, a weak pointer's cell, a string's block and a thread's JSON scratch, made at the first
parse on a worker thread and kept by it, whose three arrays may differ from the mark by as many as the scratches did.
Every other type of `async::detail` is the row's own state and held both ways: a signal wait, an I/O wait, the state
of a channel the row hands out, a mutex's or a stop source's state. A mark that holds no name both ways (every name
machinery, or the threads and timers held from above) could fail on neither a new leak nor a fix: it fails as a
mistake of the table, and the harness's own test checks every mark of the table for it. Their number follows the phase of
the loops, the load and the worker a parse ran on: two recordings of one tree, each case in a process of its own,
differed in them on 17 of the 94 cases. The case takes its steady counts
until they lie within its mark's ranges, within the net, and passes only then, printing its mark and what it
leaves. Each marked case runs in a process of its own, the program started again with the case alone and
`SGCL_DROP_IN_CHILD` set, without this run's `GTEST_SHARD_INDEX`, `GTEST_TOTAL_SHARDS` and `GTEST_OUTPUT`, its
status the case's, and failing when the child ran no case (a file the case writes, `SGCL_DROP_RAN`): what the marked rows before it leave stays for the life of their
process and goes round its loops, and in one process it moved every count of the cases after it (two recordings in
one process agreed on 58 of the 94 cases). One that leaves more fails as a new leak; one that leaves less fails with
`leaves less than its mark: take the mark off, or lower its count`, so that the package that fixes the defect, or
changes the model, sees it and changes the mark with the change; each names the counts that differ, as the harness's
own test prints them for its row with one descriptor too many:

```text
drop::self_check Dropped leaves more than its mark, a new leak: descriptors: 2, mark 1
```

A marked case without `.left` fails, printing what it leaves. `.known_hang` marks a case that hangs: it is skipped
with its defect, not run, since it would leave a stuck thread. No row carries it today.

The harness's own test, `DropHarness` in the same program, holds the verdict both ways on a row of its own that opens
descriptors and closes them at its teardown, marked `descriptors +1`: one descriptor passes, two fail as a new leak,
none fails with the text to take the mark off. It also reads the mark's form back as written, holds a row's own
state of `async::detail` both ways (a second signal wait is a new leak), checks that every mark of the table holds a
name both ways and that one holding none fails, and keeps a signal channel past the count beside an armed timer,
which fails as a leak; a partner's connection whose weak timer, in a heap at the count before, fires during a case
that leaves nothing passes.

Of the 179 rows of the tree of 4b36da61a, 1 is marked known, 28 alive and 3 undecided:

- Known: the cycle case of `net::http::test_server`, whose serving holds the routes, so that a handler that reaches
  the test server keeps it, against its page, which says the sweep closes it.
- Alive, by the model the coordinator decided: the clients, connections and listeners whose own tasks (a reader, a
  listener's loop, a keep-alive) hold their state until `close()`, so that a handle dropped without it keeps its
  connection or its socket: `net::amqp::client`, `channel` and `consumer`, `net::dtls::listener`,
  `net::jsonrpc::peer`, `net::mqtt::client`, `net::nats::client`, `net::sftp::client` and `file`, `net::ssh::client`
  and `session`. Their pages do not say so yet.
- Alive, by their pages: `net::dtls::connection` (its tasks keep it while it runs) and `net::grpc::client_call` (a
  call dropped unfinished runs to its end); `async::tick` (the timer holds the channel until it is closed) and
  `async::signals` (the registration holds the channel until it is forgotten).
- Alive, by `async_serve`: the servers the program serves (`net::dns::name_server`, `net::grpc::server`,
  `net::http::server`, `net::imap::server`, `net::mqtt::broker`, `net::ntp::server`, `net::pop3::server`,
  `net::smtp::server` and `message`, `net::snmp::agent`, `net::socks5::server`, `net::ssh::server`), and
  `net::http::response_writer`, whose connection waits for a handler of the program's that never returns.
- Undecided: `io::watch` (its watch's descriptors), `io::size_changes` (its wait for the signal) and
  `net::grpc::watch_health` (its call and connection), whose channels dropped open keep what feeds them; their pages
  end them only at the stop or the channel's close.

A row with no path back in its cycle case carries the reason in `.no_cycle`: 155 rows give that the object keeps no
value or callable of the program's in the form the row makes it.

## What it does not cover

- The script reads declarations, not bodies. A class that opens a resource and declares none of `close()`,
  `async_close()`, `stop()`, `cancel()`, `shutdown()` and `join()` is listed only through `OPENS_WITHOUT_CLOSE`, a
  table kept by hand; `--check` fails for an entry whose type is gone, never for a type missing from it. A resource
  ended by another name (`release()`, `finish()`), a stop that takes a parameter and a base reached through an alias
  or a macro are not seen either. Listing them without the table would take reading the bodies: which system calls a
  class's state makes.
- A function is listed only when its declared result names a channel. A function that returns a generator (its
  frame runs only when its consumer asks, and `async::generator`'s own row drops one), a watch's receiver or another
  range fed by the program's own sends, a function that starts a task and hands out only a registration or a task
  (`async::task`'s row covers a dropped task), and a resource handed out as a field of a value of another name are
  not seen. A method that hands out a channel its object holds is left to its object's row only through
  `CHANNEL_OF_A_ROW`, kept by hand.
- A base is followed by its last name, so two classes of one name in two namespaces both give their `close()` to a
  class deriving either.
- A row makes the smallest live object of its type, in one form: a resource that only another form opens (another
  constructor, an option, a state reached after some traffic) is not dropped. A cycle through a callback is made only
  where that form takes one: the cycle case of 155 rows runs as garbage.
- The counts are of this process: descriptors, threads, armed timers and live managed objects. Plain memory, a child
  process, a file or a shared memory name left on disk, a lock held, and the state a remote peer keeps are not
  counted, except as the descriptor or object that holds them. A count is compared as a sum, so a case that frees one
  descriptor and keeps another passes.
- What a timer of the library holds for less than the net (30 s) passes as no leak: the counts are taken until they
  come back, and an object a timer keeps to its deadline comes back with it. The rows whose objects dial set the
  client's connect timeout to 1 s for that reason (a won dial leaves its deadline's timer, and the closed channel it
  holds, in the heap until it), 2 s where the deadline covers a login or a handshake too (imap and pop3 clients,
  websocket); the websocket client's ping interval is 1 s, since what a dropped one leaves comes back only at its next
  ping (28.5 s of the 30 with the default interval). Each case prints how long its counts took, so that one near the
  net is seen.
- A timer of a partner the row keeps alive is counted for as long as it stays armed, and a read of a connection that
  waits under a deadline arms one that stays in its heap, weak on the connection, until its point, also after the
  deadline is cleared. The server of `net::http::response_writer`'s row therefore reads its requests under no deadline
  (`idle_timeout` and `read_header_timeout` zero): with the defaults, its connection's first read waited only when the
  harness's peer wrote the request after the server had accepted and read, an order that load decides, and left
  `idle_timeout`'s timer armed 120 s, past the plain build's net (DESIGN 1323).
- A marked case is held to the range its recordings saw, and to the descriptors and its own types both ways, but its
  threads and timers only from above (a timer row's timers both ways) and the runtime's machinery not at all: a
  second leak of a marked row that adds only a timer within the recorded range, or only a task parked in a select,
  stays unseen until the mark is taken off. A marked case passes at the first steady look within its ranges, within the net.
- The types left out as the runtime's own hide a leak of those types. Two timers weak on one object share one cell
  but count two, so the allowance for weak cells may pass one cell a case keeps beside them; since the allowance is
  never below the count before, a cell the case keeps also passes beside a cell freed with its timer (a sum, as the
  descriptors). A partner's connection that lives through the count and waits under a deadline for the first time
  during the case makes its weak cell then, kept with the connection, and the case is charged it. A row's setup rules
  it out by making such a partner wait once under a deadline before the count: the cell lives as long as the
  connection, so it then stands in the count before. A connection the partner makes for the case is no such partner:
  it ends with the case.
- A marked case's state may not change with time inside the net: what it leaves is recorded within 5 s and judged
  until the first steady window agrees, and each look is a forced collection, which load and a sanitizer slow. The net
  is 30 s times the sanitizer's factor (`tests/common/eventually.h`): 90 s under the address sanitizer, 60 s under the
  undefined behaviour sanitizer, 300 s under the thread sanitizer. A deadline of the row's object or of its partners
  that ends after the recording and within the net (a handshake's, a connect's, a head's, an idle connection's) and
  ends there what the count judges exactly (an object, a descriptor) leaves less once it has passed, so the same row
  passes when its first agreeing window comes before the deadline and fails, leaving less than its mark, when it comes
  after. The timers are no such state: a timer leaves its heap at its point or, cancelled, when it is swept, and the
  count reads the timers from above, so a case with fewer timers than its mark agrees (`net::ssh::client`, `session`,
  `net::sftp::client`, `file` and `net::smtp::message`, recorded at 35 s, leave fewer and nothing else less). A
  deadline of 1 s or less may end inside the first window of the counts (`net::grpc`'s client rows' connect and idle
  timeouts, 1 s and 300 ms): the state after it is the recorded one and lasts, so a window across it only delays the
  agreement. Against the longest net, 300 s, no marked row has a deadline of the first kind but the two below (DESIGN
  1516): a maker of a marked row gives each such deadline pending at the count an hour, or none, or makes its peer
  finish the step the deadline guards. The rows that needed it: `net::socks5::server` (the handshake's `timeout`, 30 s
  by default), `net::http::server` (`read_header_timeout`, 10 s), `net::imap::server` (`login_timeout`, 60 s),
  `net::ssh::server` (`login_grace_time`, 120 s) and `net::smtp::server` (`timeout`, 5 min) an hour;
  `net::nats::client`, `net::amqp::client`, `channel`, `consumer` and `net::mqtt::client` (the connect's `timeout`, 30
  s, whose deadline's state stays until its time) an hour, and their exchanges inside the net too: amqp's `heartbeat`
  (the tests' broker offers none, the client's 60 s is taken, and a broker silent for twice it ends the connection),
  nats' `ping_interval` (2 min) and mqtt's `keep_alive` (60 s); `net::grpc::client_call` (the fixture's server holds
  the stream open an hour); `net::grpc::server` (its peer writes the whole client preface and acknowledges the
  server's SETTINGS: no field sets the preface's 10 s nor SETTINGS' 10 s), `net::mqtt::broker` (a whole CONNECT, keep
  alive 0: no field sets the CONNECT's 10 s) and `net::http::test_server`'s cycle case (a whole request, answered; no
  field of test_server sets the head's 10 s; the row's setup has a request answered first, so that what the process
  makes once for its first response, the time-zone table of its `Date`, stands in the count before). The two left, a
  limit: `net::grpc::server` and `net::http::test_server`'s cycle case end with their connection idle under the http
  server's `idle_timeout`, 120 s, which no field of the grpc server or of test_server sets: past the plain build's net
  and the address and undefined behaviour sanitizers', inside the thread sanitizer's, where a case of either that has
  not agreed by then changes state by the idle close (the connection's descriptor and records gone) and fails. A
  recording past the plain build's net, `SGCL_DROP_RECORD_WAIT=35`, shows a row that breaks the rule there; a
  sanitizer's net takes a longer wait (up to 600 s). An unmarked row's maker is the other way round: a deadline short
  enough to end before the counts come back (1 s or 2 s, above).
- The threads are counted on macOS by the process's task information and on Linux by `/proc/self/task`, UNTESTED;
  elsewhere not at all.

## Its test

`tests/tools/drop_unclosed_test.py`, the ctest `drop_unclosed_test` (label `tools`, a timeout of 120 s), writes a
scratch tree of headers with the forms the list takes (a class with `close()`, a struct with `async_close()`, a public
member class, a class defined out of its enclosing class and given `close()` by a `detail` base, a class given
`cancel()` by a provider, a class with `stop()`, a free function returning a channel and its overload, one returning an
`expected` of a channel, an inline one, a public method returning a `receive_channel`) and those it leaves (a private
`close()`, a call of `close()` in an inline body, a private member class, the classes of a namespace `detail` and of a
directory `detail/`, a `stop()` returning a stop token, a static `join()` with a parameter, an interface value, a
private method returning a channel, one in a namespace `detail`, a channel parameter, a function of
`sgcl/async/channel.h`, a method of `CHANNEL_OF_A_ROW`). It holds the script's list to the
expected names and kinds, and its check to a table with a row for each and an `#if` pair (no problem), without a row,
with a stale row, with two rows of one type, with an entry of `OPENS_WITHOUT_CLOSE` no header declares and with an
entry of `CHANNEL_OF_A_ROW` no header declares (each stale entry named, nothing else); then the command line's `--check` over the scratch tree (status 1, the type named), its
`--json` over the scratch tree (each type's name, kind, header and line) and its `--check` over the real tree (status
0). The real tree's check takes nearly all of the test's time, 3.3 to 4.2 s of CPU time; the timeout of 120 s is about
30 times that, a net for a load that stretches the wall time, not a measure of the script.

```sh
python3 -I tests/tools/drop_unclosed_test.py
```

## See also

- [The tools](README.md)
- [The rules lint](rules_lint.md): R4 lists a local an opening call made with no `close()` on some path out
