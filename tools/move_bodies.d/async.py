# The async module's tables for tools/move_bodies.py (DESIGN 570/571)
#
# By hand before the tool (2026-10-12, package cm-a): circuit_breaker's
# templates (call, _co_call) reach the state through _allow and _end, calls
# into the library; supervisor::add hands the child to _add; operation's
# debug flag is in every build (DESIGN 571 point 4).
FORCE_MOVE = {
    # the runtime's singletons: defined once, in the library (one runtime
    # per process, also with a shared library), whatever their callers
    "sgcl/async/detail/scheduler_core.h": ("make_scheduler_instance",),   # scheduler_instance: an inline load of scheduler_singleton
    "sgcl/async/reactor.h": ("reactor_instance",),
    "sgcl/async/timer.h": ("timers_instance",),
    "sgcl/async/blocking.h": ("blocking_pool_instance",),
    "sgcl/async/signal.h": ("signals_instance",),
    # a hidden state reached through the alias State (make_tracked<State>
    # in the constructors) or a parameter (s->), which the tool does not see
    "sgcl/async/barrier.h": ("barrier",),
    "sgcl/async/circuit_breaker.h": ("circuit_breaker", "_allow", "_end"),
    "sgcl/async/supervisor.h": ("supervisor",),
    "sgcl/async/debounce.h": ("pace_run", "_make"),
    "sgcl/async/rate_limiter.h": ("_start",),
}
# hidden states (DESIGN 571 point 2): the state struct, the handle's member
HIDDEN = {
    "sgcl/async/barrier.h": (("BarrierState", "_s"),),
    "sgcl/async/circuit_breaker.h": (("BreakerState", "_s"),),
    "sgcl/async/supervisor.h": (("SupervisorState", "_s"),),
    "sgcl/async/rate_limiter.h": (("RateState", "_s"),),
    "sgcl/async/debounce.h": (("PaceState", "_s"),),
}
# Exceptions to HIDDEN, their layout frozen instead (DESIGN 571 point 3), the
# asserts written by tools/layout_asserts.py from LAYOUT_STATES: (header, the
# type as the layout dump names it, its name in the header), and
# LAYOUT_HANDLES: (header, one instantiation spelled in namespace sgcl)
#   MutexState, WaitGroupState, StopState, and semaphore, shared_mutex,
#     once, whose state is the object itself: lock and unlock, add and done,
#     stop_requested, acquire and release, call_once are atomic-like
#     operations, their fast path an atomic or two, inline
#   GroupState (task_group): go() and try_go() are templates over the
#     child's type whose runner coroutine reads the state (per task); a
#     runner of task<> instead would cost a frame per child
#   FlightTable (singleflight): the join and the end of a call are
#     templates over the call's result type that read the shard's table
#   BlockingJobBase (blocking): spawn_blocking's and go_blocking's jobs are
#     templates over the closure whose compute() and destructor read its
#     callable_ended flag, in the padding after queue_state (DESIGN 1432)
#   the templates (channel, promise, watch, broadcast, pool, event's
#     ChannelState<void>): the layout of one instantiation each
LAYOUT_STATES = [
    ("sgcl/async/mutex.h", "sgcl::async::detail::MutexState", "MutexState"),
    ("sgcl/async/wait_group.h", "sgcl::async::detail::WaitGroupState", "WaitGroupState"),
    ("sgcl/async/stop_token.h", "sgcl::async::detail::StopState", "StopState"),
    ("sgcl/async/semaphore.h", "sgcl::async::semaphore", "semaphore"),
    ("sgcl/async/shared_mutex.h", "sgcl::async::shared_mutex", "shared_mutex"),
    ("sgcl/async/once.h", "sgcl::async::once", "once"),
    ("sgcl/async/task_group.h", "sgcl::async::detail::GroupState", "GroupState"),
    ("sgcl/async/singleflight.h", "sgcl::async::detail::FlightTable", "FlightTable"),
    ("sgcl/async/blocking.h", "sgcl::async::detail::BlockingJobBase", "BlockingJobBase"),
]
LAYOUT_HANDLES = [
    ("sgcl/async/channel.h", "async::channel<int>"),
    ("sgcl/async/promise.h", "async::promise<int>"),
    ("sgcl/async/watch.h", "async::watch<int>"),
    ("sgcl/async/broadcast.h", "async::broadcast<int>"),
    ("sgcl/async/event.h", "async::event"),
    ("sgcl/async/mutex.h", "async::mutex"),
    ("sgcl/async/wait_group.h", "async::wait_group"),
    ("sgcl/async/stop_token.h", "async::stop_token"),
    ("sgcl/async/stop_token.h", "async::stop_source"),
    ("sgcl/async/stop_token.h", "async::stop_channel"),
    ("sgcl/async/task_group.h", "async::task_group"),
    ("sgcl/async/delay_queue.h", "async::delay_queue<int>"),
]

# The include diet (DESIGN 572, 2026-10-13): the bodies over 3 lines that stayed
# for being called from a path kept inline (the runtime's threads, their loops
# and the lifecycle, the slow paths of the waits, the error texts), the ones
# under an SGCL_INLINE_HOT no per-task path asks for (the marker taken off:
# a start, a stop, a signal handler, a retry's next delay) and the coroutines
# (no non-template coroutine body in a public header). Kept inline (KEEP):
# Scheduler::_push_local and _wake_one_if_none_looking, the enqueue of every
# task made ready (enqueue_on_workers, _gather), and WaitGroupState::add, the
# count's add its frozen layout is for (header_budget.d/async.txt)
_DIET = {
    "sgcl/async/blocking.h": ("_run", "_start", "statistics", "stop", "submit",),
    "sgcl/async/condition_variable.h": ("_co_wait", "_wait", "notify_all",),
    "sgcl/async/coroutine.h": ("wait",),
    "sgcl/async/parallel.h": ("_fail", "claim", "parallel_lane", "rethrow", "wait",),
    "sgcl/async/pool.h": ("message",),
    "sgcl/async/promise.h": ("fail",),
    "sgcl/async/rate_limiter.h": ("_sleep", "block", "message",),
    "sgcl/async/reactor.h": ("Reactor", "_close_queue", "_close_to_workers", "_end", "_lock", "_run", "_seat_wake_poller", "_start", "_sweep", "_take_all", "_take_one_shot", "_wake_overflow", "_wake_parked", "_wake_watch", "_watch", "arm", "cancel", "fire", "interrupt", "poll_wake", "publish", "push", "release", "remove", "reset", "slot", "stop", "watch", "watch_exit",),
    "sgcl/async/retry.h": ("next", "retry_uniform",),
    "sgcl/async/run.h": ("run_watch",),
    # the scheduler's class and its queues in scheduler_core.h since DESIGN 1104, the batch of wakes in scheduler.h
    "sgcl/async/detail/scheduler_core.h": ("_clear_dead_stack", "_clear_taken", "_dispatch", "_enqueue_batch", "_find_work", "_inbox_leave", "_inbox_lock", "_inbox_take", "_keep_looking", "_leave_with_work", "_poll", "_pop_local", "_push_global", "_random", "_resolve_workers", "_resume_timers", "_run", "_sleep", "_start", "_steal", "_take_own", "_wake_all", "_wake_one", "_work_elsewhere", "_pop_wait", "set_workers", "statistics", "stop", "workers",),
    "sgcl/async/scheduler.h": ("_flush", "~Clear", "~Hold",),
    "sgcl/async/semaphore.h": ("_block", "_enqueue", "_grant", "lock", "wake",),
    "sgcl/async/shared_mutex.h": ("_round_or_new", "_wait_shared",),
    "sgcl/async/signal.h": ("_deliver", "_handler", "_run", "_start", "forget", "ignore", "notify", "reset", "stop",),
    "sgcl/async/stop_token.h": ("_arm", "stop",),
    "sgcl/async/supervisor.h": ("message", "supervisor_error",),
    "sgcl/async/task_group.h": ("_co_wait", "fail", "rethrow", "wait",),
    "sgcl/async/task_local.h": ("find_task_local",),
    "sgcl/async/timer.h": ("_lower", "_notify", "_open_queue", "_refused", "_run", "_sleep", "_start", "add", "add_timer", "advance_to", "clock_changed", "run", "size", "stop", "thread_running", "wait_for_idle_workers", "~Timers",),
    "sgcl/async/wait_group.h": ("_wait",),
    "sgcl/async/watch.h": ("close",),
    "sgcl/async/when.h": ("await_resume", "first_finished",),
}
for _h, _names in _DIET.items():
    FORCE_MOVE[_h] = tuple(FORCE_MOVE.get(_h, ())) + _names
# never moved: the generated layout asserts (tools/layout_asserts.py), the program's own check of a
# frozen layout, and the per-task paths above
KEEP = {h: ("_abi_layout",) for h in ("sgcl/async/mutex.h", "sgcl/async/once.h", "sgcl/async/semaphore.h",
                                      "sgcl/async/shared_mutex.h", "sgcl/async/singleflight.h", "sgcl/async/stop_token.h",
                                      "sgcl/async/task_group.h")}
KEEP["sgcl/async/wait_group.h"] = ("_abi_layout", "add")
KEEP["sgcl/async/detail/scheduler_core.h"] = ("_push_local", "_wake_one_if_none_looking", "scheduler_instance", "resume_frame", "pop", "take")
# per co_await / per frame (reg-asyncio 2026-10-14: async.mutex/await/exhop +4…6% out of line)
KEEP["sgcl/async/coroutine.h"] = ("await",)
KEEP["sgcl/async/mutex.h"] = ("_abi_layout", "~guard")
KEEP["sgcl/async/rate_limiter.h"] = ("_abi_layout", "allow", "take", "current")
# found by the combined run of tools/header_budget.py (the per-header audit
# missed them): once's failure path, shared_mutex's try_lock (a writer's
# attempt, not the lock's fast path), wait_group's task wait (a coroutine)
for _h, _names in {
    "sgcl/async/once.h": ("_fail", "_rethrow"),
    "sgcl/async/shared_mutex.h": ("try_lock",),
    "sgcl/async/wait_group.h": ("_co_wait",),
}.items():
    FORCE_MOVE[_h] = tuple(FORCE_MOVE.get(_h, ())) + _names
