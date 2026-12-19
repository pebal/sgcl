//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The immutable module: the immutable containers in a namespace of
// their own, sgcl::immutable::vector, list, map
// and set, every operation of which returns a new container that shares
// all but the path it changed with the old one, which stays as it was;
// diff and merge3 of two versions (diff.h).
#pragma once

// IWYU pragma: begin_exports (the module's umbrella: every header it includes is its API)
#include <sgcl/immutable/diff.h>
#include <sgcl/immutable/list.h>
#include <sgcl/immutable/map.h>
#include <sgcl/immutable/set.h>
#include <sgcl/immutable/vector.h>
// IWYU pragma: end_exports
