//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// SGCL_API: what the library exports (DESIGN 571). The library is built with
// -fvisibility=hidden; a function or a variable it defines that programs
// call or read (the public API, and the detail that header-inline code
// needs) is declared SGCL_API. In the static library (the default) it is
// nothing: the program and the library are one image, and the program's
// Release flags hide both. In the shared library (SGCL_SHARED, which CMake
// gives the library and every program that links it) it exports the
// definition from the library and imports it into the program.
#if defined(SGCL_SHARED)
#if defined(_WIN32)
#if defined(SGCL_BUILDING_LIBRARY)
#define SGCL_API __declspec(dllexport)
#else
#define SGCL_API __declspec(dllimport)
#endif
#else
#define SGCL_API __attribute__((visibility("default")))
#endif
#else
#define SGCL_API
#endif

// SGCL_TYPE_VISIBLE: a type whose identity crosses the shared library's
// boundary in a throw (DESIGN 580): bad_expected_access and every error
// type E of the library. The library is built with -fvisibility=hidden, and
// a hidden type has a typeinfo of its own in each image (clang: unique,
// compared by address), so a bad_expected_access<E> thrown in the library
// is another type to the program's catch; one of default type visibility
// has a typeinfo compared by name. Clang's type_visibility gives it to the
// type's typeinfo and vtable alone, never to its functions and data
// members (they stay as SGCL_API makes them). GCC has no type_visibility:
// its visibility, which takes the members along. The template and E must
// both have it (the instantiation's is the lower of theirs).
#if defined(__clang__)
#define SGCL_TYPE_VISIBLE __attribute__((type_visibility("default")))
#elif defined(__GNUC__)
#define SGCL_TYPE_VISIBLE __attribute__((visibility("default")))
#else
#define SGCL_TYPE_VISIBLE
#endif

// SGCL_WEAK_OVERRIDE: the target's linker replaces a weak definition by a
// strong one of the same name, without an error, whichever object comes
// first, archive members included. Documented for Mach-O (the N_WEAK_DEF
// symbol flag, <mach-o/nlist.h>; ld64 coalesces weak definitions and a
// strong one wins) and for ELF (the System V gABI, symbol binding STB_WEAK:
// "if a defined global symbol exists, the appearance of a weak symbol with
// the same name will not cause an error"; the link editor takes the global
// one). Not on Windows: PE/COFF has no such rule documented for every
// compiler there (MSVC, clang-cl, MinGW), so it is off for all of them.
// Its use: net's DNS transports as constants of the link
// (src/net/detail/dns_resolver.h)
#if (defined(__clang__) || defined(__GNUC__)) && !defined(_WIN32)
#define SGCL_WEAK_OVERRIDE 1
#endif
