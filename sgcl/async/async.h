//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The async module: coroutines and generators, the scheduler, executors and strands, task-local values, channels, broadcasts and select, timers and the clock, timeouts, the signals of the process, stop tokens, rate limiting, calls shared per key, retries with backoff, circuit breakers, debounced and throttled calls, pools of resources, supervisors of tasks, a barrier, the synchronization of tasks, cells of the latest value watched for changes, task groups, promises, the blocking pool, the reactor, loops spread over the workers.
#pragma once

// IWYU pragma: begin_exports (the module's umbrella: every header it includes is its API)
#include <sgcl/async/generator.h>
#include <sgcl/async/barrier.h>
#include <sgcl/async/blocking.h>
#include <sgcl/async/broadcast.h>
#include <sgcl/async/cache_load.h>
#include <sgcl/async/channel.h>
#include <sgcl/async/circuit_breaker.h>
#include <sgcl/async/condition_variable.h>
#include <sgcl/async/coroutine.h>
#include <sgcl/async/debounce.h>
#include <sgcl/async/delay_queue.h>
#include <sgcl/async/event.h>
#include <sgcl/async/every.h>
#include <sgcl/async/executor.h>
#include <sgcl/async/family.h>
#include <sgcl/async/mutex.h>
#include <sgcl/async/once.h>
#include <sgcl/async/parallel.h>
#include <sgcl/async/pool.h>
#include <sgcl/async/promise.h>
#include <sgcl/async/rate_limiter.h>
#include <sgcl/async/retry.h>
#include <sgcl/async/singleflight.h>
#include <sgcl/async/reactor.h>
#include <sgcl/async/run.h>
#include <sgcl/async/scheduler.h>
#include <sgcl/async/select.h>
#include <sgcl/async/semaphore.h>
#include <sgcl/async/shared_mutex.h>
#include <sgcl/async/signal.h>
#include <sgcl/async/stop_token.h>
#include <sgcl/async/supervisor.h>
#include <sgcl/async/task_group.h>
#include <sgcl/async/task_local.h>
#include <sgcl/async/timeout.h>
#include <sgcl/async/timer.h>
#include <sgcl/async/wait_group.h>
#include <sgcl/async/watch.h>
#include <sgcl/async/when.h>
// IWYU pragma: end_exports
