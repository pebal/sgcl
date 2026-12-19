//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/async/mutex.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/async/mutex.h>

// mutex::guard::~guard is inline again (reg-asyncio 2026-10-14: a call per
// unlock, async.mutex +6% out of line): nothing of mutex.h is compiled here
