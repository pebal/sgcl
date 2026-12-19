//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The rule for platform headers: sgcl/io/os.h declares the two calls of
// sysdir(3) that io's known directories ask on macOS (documents_dir,
// downloads_dir, desktop_dir, pictures_dir, data_dir, state_dir) under names
// of its own, bound by asm labels to the system's symbols, rather than
// through <sysdir.h>, whose SYSDIR_* enumerators would reach every program
// that includes sgcl/io.h. This file includes the real header (a test may)
// and holds the declarations against it: each function the same symbol and
// the same type as the calling convention passes it
// (tests/common/platform_abi.h), each directory and domain the SDK's value,
// the buffer the size sysdir(3) asks for, and an enumeration made both ways
// gives the same paths. Checked against the macOS 26.5 SDK (Xcode's
// MacOSX.sdk).
#if defined(__APPLE__)

#include <tests/types.h>

#include <limits.h>
#include <sysdir.h>

#include <sgcl/io/os.h>
#include <tests/common/platform_abi.h>

#include <cstring>
#include <string>

namespace sysdir = sgcl::io::detail::sysdir;
namespace shape = sgcl_test::abi;

// the directories and the domain
static_assert(sysdir::Documents == SYSDIR_DIRECTORY_DOCUMENT);
static_assert(sysdir::Desktop == SYSDIR_DIRECTORY_DESKTOP);
static_assert(sysdir::Caches == SYSDIR_DIRECTORY_CACHES);
static_assert(sysdir::ApplicationSupport == SYSDIR_DIRECTORY_APPLICATION_SUPPORT);
static_assert(sysdir::Downloads == SYSDIR_DIRECTORY_DOWNLOADS);
static_assert(sysdir::Pictures == SYSDIR_DIRECTORY_PICTURES);
static_assert(sysdir::UserDomain == SYSDIR_DOMAIN_MASK_USER);

// the path buffer: PATH_MAX bytes and the NUL, as sysdir(3) asks
static_assert(sizeof(sgcl::io::detail::SysdirAnswer::path) >= PATH_MAX);

// the functions' types
static_assert(shape::same_function(&sysdir::sgcl_sysdir_start_search_path_enumeration, &::sysdir_start_search_path_enumeration));
static_assert(shape::same_function(&sysdir::sgcl_sysdir_get_next_search_path_enumeration, &::sysdir_get_next_search_path_enumeration));

// Every declaration the system's symbol
TEST(IoKnownDirsPlatform_Tests, TheDeclarationsAreTheSdks) {
    EXPECT_TRUE(shape::same_symbol(&sysdir::sgcl_sysdir_start_search_path_enumeration, &::sysdir_start_search_path_enumeration, "sysdir_start_search_path_enumeration"));
    EXPECT_TRUE(shape::same_symbol(&sysdir::sgcl_sysdir_get_next_search_path_enumeration, &::sysdir_get_next_search_path_enumeration, "sysdir_get_next_search_path_enumeration"));
}

// Every directory the library asks for, enumerated through the declarations
// and through the SDK's: the same paths, in the same order, to the same end
TEST(IoKnownDirsPlatform_Tests, EnumeratedBothWaysTheSame) {
    for (unsigned kind : {sysdir::Documents, sysdir::Desktop, sysdir::Caches, sysdir::ApplicationSupport, sysdir::Downloads, sysdir::Pictures}) {
        unsigned ours = sysdir::sgcl_sysdir_start_search_path_enumeration(kind, sysdir::UserDomain);
        sysdir_search_path_enumeration_state theirs =
            ::sysdir_start_search_path_enumeration(sysdir_search_path_directory_t(kind), SYSDIR_DOMAIN_MASK_USER);
        int paths = 0;
        for (int i = 0; i < 16; ++i) {
            char a[PATH_MAX + 1] = {};
            char b[PATH_MAX + 1] = {};
            ours = sysdir::sgcl_sysdir_get_next_search_path_enumeration(ours, a);
            theirs = ::sysdir_get_next_search_path_enumeration(theirs, b);
            EXPECT_EQ(ours, theirs) << kind;
            if (ours == 0 || theirs == 0) {
                break;
            }
            EXPECT_STREQ(a, b) << kind;
            EXPECT_EQ(std::strncmp(a, "~/", 2), 0) << a;   // the user's domain: under the home
            ++paths;
        }
        EXPECT_EQ(ours, 0u) << kind;   // ended
        EXPECT_EQ(paths, 1) << kind;   // one path in the user's domain
    }
}

#endif
