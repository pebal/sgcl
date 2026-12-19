//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The office module (DESIGN 619): office documents and data files that need
// compress and encoding — spreadsheets (XLSX, ODS), later documents and
// presentations, and the columnar and row files (Avro containers, Arrow IPC)
#pragma once

// IWYU pragma: begin_exports (the module's umbrella: every header it includes is its API)
#include <sgcl/office/arrow.h>
#include <sgcl/office/avro_file.h>
#include <sgcl/office/error.h>
#include <sgcl/office/sheets.h>
// IWYU pragma: end_exports
