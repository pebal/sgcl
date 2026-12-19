//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The providers of the library (namespace mixin): a provider gives a class
// the shared methods of a family it declares in its `families` line
// (family.h: the tags, req::declares). README: docs/sgcl/core/mixin/README.md
#pragma once

// IWYU pragma: begin_exports (the providers' umbrella: every provider it includes is its API)
#include <sgcl/core/family.h>
#include <sgcl/core/req.h>
#include <sgcl/core/mixin/comparable.h>
#include <sgcl/core/mixin/container_adapter.h>
#include <sgcl/core/mixin/container_ops.h>
#include <sgcl/core/mixin/lookup.h>
#include <sgcl/core/mixin/text.h>
#include <sgcl/core/mixin/weak_container.h>
// IWYU pragma: end_exports
