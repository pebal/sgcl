//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The time module: dates of the calendar, time zones, instants in a time
// zone, the time elapsed, and their text. A span of time
// is sgcl::duration, in core (core/duration.h), since the timers of async
// take one too.
#pragma once

// IWYU pragma: begin_exports (the module's umbrella: every header it includes is its API)
#include <sgcl/time/calendar.h>
#include <sgcl/time/cron.h>
#include <sgcl/time/date.h>
#include <sgcl/time/datetime.h>
#include <sgcl/time/error.h>
#include <sgcl/time/layout.h>
#include <sgcl/time/localized.h>
#include <sgcl/time/period.h>
#include <sgcl/time/stopwatch.h>
#include <sgcl/time/zone.h>
// IWYU pragma: end_exports
