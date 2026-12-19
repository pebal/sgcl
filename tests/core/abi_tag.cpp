//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The library and its programs agree on their build (DESIGN 571 point 5):
// the link-time tag (sgcl/core/detail/settings.h: SGCL_ABI_SYMBOL) spells
// this build's settings, and every SGCL_* macro the preprocessor tests in a
// header under sgcl/ (every module) is in the tag or listed here with the
// reason a program built with another value than its library still runs
// as its library does (a mismatch of the tag fails to link: ctest
// log_level_program). The settings of the library's build (DESIGN 573:
// SGCL_LIBRARY_SETTINGS in CMakeLists.txt, src/core/detail/library_settings.h)
// are named by no header at all: a future inline read of one fails here.
// And the marker of one engine per process (src/core/detail/engine.h), which
// engine_exit.cpp exercises with a plugin: its text and its liveness.
// (Ported from the configuration list of the header-only engine, branch
// engine-single, tests/core/configuration.cpp.)
#include <gtest/gtest.h>

#include <sgcl/core.h>
#include <src/core/detail/engine.h>   // the engine's marker, the library's own header
#include <tests/source_root.h>

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <regex>
#include <set>
#include <string>
#include <vector>

namespace {
    // The macros tested in the headers (sgcl/, every module) that are not in
    // the tag, each with its reason. A new SGCL_* macro tested in a header
    // goes into the tag (SGCL_ABI_SYMBOL) or here; a tunable goes to the
    // library (SGCL_LIBRARY_SETTINGS), where no header names it.
    const std::map<std::string, const char*> not_in_tag = {
        {"SGCL_DESCRIBE_PER_OBJECT", "a test-only setting (tests_describe_per_object): the default view of a type made object by object instead of once (field_list.h); each image's own instances of the type's operations carry the choice (ValueOps::per_object) to the library's walks; the layouts are the same"},
        {"SGCL_SAME_TYPE_BY_NAME", "derived from SGCL_SHARED (listed) and the C++ library's typeinfo comparison (libc++'s implementation): the build kind and the target, the same for the library and every program that links it"},
        {"SGCL_RANGES_OWN", "which C++23 item of core/ranges.h a program takes, the standard library's or the library's own (DESIGN 528): templates of the program only, no symbol or layout of the compiled library depends on it"},
        {"SGCL_RANGES_STD_AS_CONST", "which C++23 item of core/ranges.h a program takes, the standard library's or the library's own (DESIGN 528): templates of the program only, no symbol or layout of the compiled library depends on it"},
        {"SGCL_RANGES_STD_AS_RVALUE", "which C++23 item of core/ranges.h a program takes, the standard library's or the library's own (DESIGN 528): templates of the program only, no symbol or layout of the compiled library depends on it"},
        {"SGCL_RANGES_STD_CARTESIAN_PRODUCT", "which C++23 item of core/ranges.h a program takes, the standard library's or the library's own (DESIGN 528): templates of the program only, no symbol or layout of the compiled library depends on it"},
        {"SGCL_RANGES_STD_CHUNK", "which C++23 item of core/ranges.h a program takes, the standard library's or the library's own (DESIGN 528): templates of the program only, no symbol or layout of the compiled library depends on it"},
        {"SGCL_RANGES_STD_CHUNK_BY", "which C++23 item of core/ranges.h a program takes, the standard library's or the library's own (DESIGN 528): templates of the program only, no symbol or layout of the compiled library depends on it"},
        {"SGCL_RANGES_STD_CLOSURE", "which C++23 item of core/ranges.h a program takes, the standard library's or the library's own (DESIGN 528): templates of the program only, no symbol or layout of the compiled library depends on it"},
        {"SGCL_RANGES_STD_CONTAINS", "which C++23 item of core/ranges.h a program takes, the standard library's or the library's own (DESIGN 528): templates of the program only, no symbol or layout of the compiled library depends on it"},
        {"SGCL_RANGES_STD_ENUMERATE", "which C++23 item of core/ranges.h a program takes, the standard library's or the library's own (DESIGN 528): templates of the program only, no symbol or layout of the compiled library depends on it"},
        {"SGCL_RANGES_STD_FIND_LAST", "which C++23 item of core/ranges.h a program takes, the standard library's or the library's own (DESIGN 528): templates of the program only, no symbol or layout of the compiled library depends on it"},
        {"SGCL_RANGES_STD_FOLD", "which C++23 item of core/ranges.h a program takes, the standard library's or the library's own (DESIGN 528): templates of the program only, no symbol or layout of the compiled library depends on it"},
        {"SGCL_RANGES_STD_IOTA", "which C++23 item of core/ranges.h a program takes, the standard library's or the library's own (DESIGN 528): templates of the program only, no symbol or layout of the compiled library depends on it"},
        {"SGCL_RANGES_STD_JOIN_WITH", "which C++23 item of core/ranges.h a program takes, the standard library's or the library's own (DESIGN 528): templates of the program only, no symbol or layout of the compiled library depends on it"},
        {"SGCL_RANGES_STD_REPEAT", "which C++23 item of core/ranges.h a program takes, the standard library's or the library's own (DESIGN 528): templates of the program only, no symbol or layout of the compiled library depends on it"},
        {"SGCL_RANGES_STD_SLIDE", "which C++23 item of core/ranges.h a program takes, the standard library's or the library's own (DESIGN 528): templates of the program only, no symbol or layout of the compiled library depends on it"},
        {"SGCL_RANGES_STD_STARTS_ENDS_WITH", "which C++23 item of core/ranges.h a program takes, the standard library's or the library's own (DESIGN 528): templates of the program only, no symbol or layout of the compiled library depends on it"},
        {"SGCL_RANGES_STD_STRIDE", "which C++23 item of core/ranges.h a program takes, the standard library's or the library's own (DESIGN 528): templates of the program only, no symbol or layout of the compiled library depends on it"},
        {"SGCL_RANGES_STD_TO", "which C++23 item of core/ranges.h a program takes, the standard library's or the library's own (DESIGN 528): templates of the program only, no symbol or layout of the compiled library depends on it"},
        {"SGCL_RANGES_STD_ZIP", "which C++23 item of core/ranges.h a program takes, the standard library's or the library's own (DESIGN 528): templates of the program only, no symbol or layout of the compiled library depends on it"},
        {"SGCL_NUMERIC_OWN", "which item of core/mdspan.h and core/utility.h's saturating arithmetic a program takes, the standard library's or the library's own (DESIGN 528, 611): templates of the program only, no symbol or layout of the compiled library depends on it (mdslice's layout is its own)"},
        {"SGCL_NUMERIC_STD_MDSPAN", "SGCL_NUMERIC_OWN and the standard library's macro (listed): templates of the program only"},
        {"SGCL_NUMERIC_STD_SUBMDSPAN", "SGCL_NUMERIC_OWN and the standard library's macro (listed): templates of the program only"},
        {"SGCL_NUMERIC_STD_SATURATING", "SGCL_NUMERIC_OWN and the standard library's macro (listed): templates of the program only"},
        {"SGCL_FLOAT16_HARDWARE", "the target: arm64 with GCC or Clang (core/float16.h's conversions by the processor's FCVT; the portable form gives the same bits, tests/numeric/float16.cpp)"},
        // part of the tag, under another name: the sanitizer
        {"SGCL_ASAN", "the sanitizer, in the tag (SGCL_ABI_SANITIZER_: asan)"},
        {"SGCL_TSAN", "the sanitizer, in the tag (SGCL_ABI_SANITIZER_: tsan)"},
        {"SGCL_SKETCH_TSAN", "the thread sanitizer (in the tag); the paths it turns off are the library's (src/concurrent)"},
        {"SGCL_ABI_SANITIZER_", "the tag's own part"},
        {"SGCL_ABI_LAYOUT", "the layouts' asserts, on where the compiler and the sanitizer allow (no setting)"},
        {"SGCL_REACTOR_WORKERS_POLL", "SGCL_REACTOR_KQUEUE and SGCL_REACTOR_IN_WORKERS (in the tag)"},
        {"SGCL_MESSAGE_DATES_UNIT", "a unit marker, not a setting: src/time/message_dates.cpp defines it before the header so that the library's own unit of the bodies holds no registration object and a shared library registers nothing (DESIGN 931); no program defines it"},
        // the compiler's target, the same for the library and a program built for it
        {"SGCL_BYTES_ZVA", "the target: arm64 with GCC or Clang"},
        {"SGCL_CPU_ARM64", "the target: arm64"},
        {"SGCL_CPU_X86", "the target: x86-64"},
        {"SGCL_REACTOR_KQUEUE", "the target: macOS, FreeBSD"},
        {"SGCL_REACTOR_EPOLL", "the target: Linux"},
        {"SGCL_SIGNALS_POSIX", "the target: not Windows"},
        {"SGCL_WEAK_OVERRIDE", "the target: Mach-O or ELF (not Windows) with GCC or Clang"},
        {"SGCL_COMPRESS_BITREVERSE", "the compiler: __builtin_bitreverse32"},
        {"SGCL_FORMAT_SSE2", "the target: x86-64 (txt::format's brace search)"},
        {"SGCL_BYTES_NEON", "the target: a code path (core/detail/bytes.h; txt::identifier's ASCII head, the same result either way)"},
        {"SGCL_BYTES_SSE2", "the target: a code path (core/detail/bytes.h; txt::identifier's ASCII head, the same result either way)"},
        {"SGCL_CRYPTO_LAYOUT_ARM64", "the target alone: the keys' layout, kept whatever the paths (crypto/detail/paths.h)"},
        {"SGCL_CRYPTO_LAYOUT_X86", "the target alone: the keys' layout, kept whatever the paths (crypto/detail/paths.h)"},
        // a code path chosen from the target and a switch of the tests:
        // the same layout (the layouts' asserts hold in the portable
        // builds) and the same results (the tests hold the two paths
        // against each other), so a program built otherwise than its
        // library runs one path in its inline code and the other in the
        // library's, with the same bytes out
        {"SGCL_CODEC_NEON", "the target and SGCL_CODEC_PORTABLE: a code path"},
        {"SGCL_CODEC_PORTABLE", "a code path, the same bytes (tests_codec_portable)"},
        {"SGCL_CRYPTO_ARM64", "the target and SGCL_CRYPTO_PORTABLE: a code path"},
        {"SGCL_CRYPTO_X86", "the target and SGCL_CRYPTO_PORTABLE: a code path"},
        {"SGCL_CRYPTO_NEON", "the target and SGCL_CRYPTO_PORTABLE: a code path"},
        {"SGCL_CRYPTO_PORTABLE", "a code path, the keys' layout kept (crypto/detail/paths.h), the same results (tests_crypto_portable)"},
        {"SGCL_FFT_NEON", "the target and SGCL_MATH_PORTABLE: a code path"},
        {"SGCL_MATH_NEON", "the target and SGCL_MATH_PORTABLE: a code path"},
        {"SGCL_MATH_SSE2", "the target and SGCL_MATH_PORTABLE: a code path"},
        {"SGCL_MATH_PORTABLE", "a code path, the same results (tests/math holds the two)"},
        {"SGCL_HASH_ARM64", "the target and SGCL_HASH_PORTABLE: a code path"},
        {"SGCL_HASH_X86", "the target and SGCL_HASH_PORTABLE: a code path"},
        {"SGCL_HASH_XXH3_X86", "the target and SGCL_HASH_PORTABLE: a code path"},
        {"SGCL_HASH_PORTABLE", "a code path, the same results (tests_hash_portable)"},
        {"SGCL_TXT_ALIGN_LOOP", "an attribute aligning a loop's code (no setting)"},
        {"SGCL_REACTOR_FORCE_EPOLL", "a syntax check of the epoll branch on another system, never linked"},
        // the linkage of the library
        {"SGCL_SHARED", "the shared library: CMake gives it to the library and to every program that links it"},
        {"SGCL_BUILDING_LIBRARY", "the shared library's own build (its exports)"},
    };

    const char* const in_tag[] = {"SGCL_GENERATIONAL", "SGCL_STACK_SP", "SGCL_LOG_PRINT_LEVEL", "SGCL_REACTOR_IN_WORKERS", "SGCL_SIMULATION"};

    std::string read_file(const std::filesystem::path& path) {
        std::ifstream in(path);
        return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }

    // The settings of the library's build: SGCL_LIBRARY_SETTINGS in the
    // root CMakeLists.txt, which gives them to the library alone
    std::set<std::string> library_settings() {
        const std::string text = read_file(source_root() / "CMakeLists.txt");
        std::set<std::string> names;
        const auto begin = text.find("set(SGCL_LIBRARY_SETTINGS");
        if (begin == std::string::npos) {
            return names;
        }
        const std::string list = text.substr(begin, text.find(')', begin) - begin);
        const std::regex name(R"(\bSGCL_[A-Z0-9_]+\b)");
        for (std::sregex_iterator i(list.begin(), list.end(), name), end; i != end; ++i) {
            if (i->str() != "SGCL_LIBRARY_SETTINGS") {
                names.insert(i->str());
            }
        }
        return names;
    }

    // The headers of the public tree, every module
    std::vector<std::filesystem::path> public_headers() {
        std::vector<std::filesystem::path> paths;
        for (const auto& entry : std::filesystem::recursive_directory_iterator(source_root() / "sgcl")) {
            if (entry.is_regular_file() && entry.path().extension() == ".h") {
                paths.push_back(entry.path());
            }
        }
        return paths;
    }

    // Every SGCL_* name on a line of #if, #ifdef, #ifndef or #elif in the
    // headers under sgcl/ (a continued line read with the next), with the
    // first file it is in
    std::map<std::string, std::string> tested_macros() {
        std::map<std::string, std::string> found;
        const std::regex directive(R"(^\s*#\s*(if|ifdef|ifndef|elif)\b)");
        const std::regex name(R"(\bSGCL_[A-Z0-9_]+\b)");
        for (const auto& path : public_headers()) {
            std::ifstream in(path);
            std::string line;
            while (std::getline(in, line)) {
                if (!std::regex_search(line, directive)) {
                    continue;
                }
                std::string whole = line;
                while (!whole.empty() && whole.back() == '\\' && std::getline(in, line)) {
                    whole += line;
                }
                for (std::sregex_iterator i(whole.begin(), whole.end(), name), end; i != end; ++i) {
                    found.emplace(i->str(), std::filesystem::relative(path, source_root()).string());
                }
            }
        }
        return found;
    }

    bool is_in_tag(const std::string& macro) {
        for (const char* n : in_tag) {
            if (macro == n) {
                return true;
            }
        }
        return false;
    }
}

#define SGCL_ABI_TAG_TEXT_(x) #x
#define SGCL_ABI_TAG_TEXT(x) SGCL_ABI_TAG_TEXT_(x)

// The tag names the sanitizer, the generations, the recorded stack
// pointers, the log's level, async's layout (the seat at the reactor's
// queue) and the variant (the simulation, DESIGN 609) of this build; the timers' kqueue is the library's
// alone (DESIGN 574: their state is in src/), out of the tag
// (docs/sgcl/core/config.md: the rules), and this program links the
// library's definition of it
TEST(AbiTag_Tests, TheTagSpellsThisBuild) {
#if defined(SGCL_ASAN)
    const std::string sanitizer = "asan";
#elif defined(SGCL_TSAN)
    const std::string sanitizer = "tsan";
#else
    const std::string sanitizer = "plain";
#endif
    const std::string expected = "sgcl_abi_v7_" + sanitizer + "_g" + std::to_string(SGCL_GENERATIONAL) + "_sp" + std::to_string(SGCL_STACK_SP) + "_l"
                                 + std::to_string(SGCL_LOG_PRINT_LEVEL) + "_r" + std::to_string(SGCL_REACTOR_IN_WORKERS) + "_sim" + std::to_string(SGCL_SIMULATION);
    EXPECT_EQ(std::string(SGCL_ABI_TAG_TEXT(SGCL_ABI_SYMBOL)), expected);
    EXPECT_EQ(sgcl::detail::abi_check, &SGCL_ABI_SYMBOL);
#if defined(__APPLE__)
    EXPECT_EQ(SGCL_REACTOR_IN_WORKERS, 1);   // the default where the reactor is a kqueue
#endif
}

// A new SGCL_* macro tested in a header under sgcl/ (any module) goes into
// the tag or into not_in_tag with its reason: otherwise a program built
// with another value than its library could run against it unnoticed
TEST(AbiTag_Tests, EveryMacroTestedInTheHeadersIsInTheTagOrListed) {
    const auto macros = tested_macros();
    // the count of 2026-10-15 (DESIGN 574; SGCL_ENCODING_NEON and
    // SGCL_ENCODING_NO_NEON left the headers, SGCL_FORMAT_SSE2 came): fewer
    // is a tree not read, or a macro the headers no longer test (the bound
    // follows it down)
    EXPECT_GE(macros.size(), 38u) << "the tree was not read: " << source_root();
    const auto settings = library_settings();
    for (const auto& [macro, file] : macros) {
        EXPECT_TRUE(is_in_tag(macro) || not_in_tag.count(macro))
            << macro << " (" << file << ") is neither in the tag nor in not_in_tag"
            << (settings.count(macro) ? ": a setting of the library's build, which no header may test" : "");
        EXPECT_FALSE(is_in_tag(macro) && not_in_tag.count(macro)) << macro << " is in both";
    }
    for (const char* n : in_tag) {
        EXPECT_TRUE(macros.count(n)) << n << " is in the tag but no #if tests it in the headers";
    }
    for (const auto& [macro, reason] : not_in_tag) {
        EXPECT_TRUE(macros.count(macro)) << macro << " is listed but no #if tests it in the headers (" << reason << ")";
    }
}

// The settings of the library's build (DESIGN 573) are named by no header
// under sgcl/, in a directive or in code (comments and string literals
// aside: an environment variable may share a setting's name): the value is the
// library's, read from it (sgcl::config's extern constants), so a program
// built with another -D runs with the library's (ctest tunable_program).
// A header that reads one of the macros again fails here
TEST(AbiTag_Tests, NoHeaderNamesASettingOfTheLibrarysBuild) {
    const auto settings = library_settings();
    EXPECT_GE(settings.size(), 14u) << "SGCL_LIBRARY_SETTINGS not read from " << (source_root() / "CMakeLists.txt");
    const std::regex name(R"(\bSGCL_[A-Z0-9_]+\b)");
    const std::regex literal(R"("([^"\\]|\\.)*")");
    size_t files = 0;
    for (const auto& path : public_headers()) {
        ++files;
        std::ifstream in(path);
        std::string line;
        int number = 0;
        while (std::getline(in, line)) {
            ++number;
            const std::string code = std::regex_replace(line.substr(0, line.find("//")), literal, "\"\"");
            for (std::sregex_iterator i(code.begin(), code.end(), name), end; i != end; ++i) {
                EXPECT_FALSE(settings.count(i->str()))
                    << i->str() << " named in " << std::filesystem::relative(path, source_root()).string() << ":" << number
                    << ": a setting of the library's build, read in the library alone (src/core/detail/library_settings.h)";
            }
        }
    }
    EXPECT_GT(files, 500u);
}

// Every setting CMake keeps to the library has its default in the library's
// sources, and every default of src/core/detail/library_settings.h is in
// CMake's list: one list, which this test and CMake read
TEST(AbiTag_Tests, TheLibrarySettingsAreOneList) {
    const auto settings = library_settings();
    const std::string header = read_file(source_root() / "src" / "core" / "detail" / "library_settings.h");
    const std::regex guard(R"(#ifndef (SGCL_[A-Z0-9_]+))");
    std::set<std::string> defaults;
    for (std::sregex_iterator i(header.begin(), header.end(), guard), end; i != end; ++i) {
        defaults.insert((*i)[1].str());
    }
    EXPECT_GE(defaults.size(), 14u);
    for (const auto& d : defaults) {
        EXPECT_TRUE(settings.count(d)) << d << " has its default in library_settings.h but is not in SGCL_LIBRARY_SETTINGS";
    }
    for (const auto& s : settings) {
        if (!defaults.count(s)) {
            // a module's own (src/compress: SGCL_COMPRESS_7ZAES_FUZZ)
            bool found = false;
            for (const auto& entry : std::filesystem::recursive_directory_iterator(source_root() / "src")) {
                if (entry.is_regular_file() && read_file(entry.path()).find(s) != std::string::npos) {
                    found = true;
                    break;
                }
            }
            EXPECT_TRUE(found) << s << " is in SGCL_LIBRARY_SETTINGS but the library's sources never read it";
        }
    }
}

// The marker names this program's engine, claimed at the load: alive at
// its address, with its nonce
TEST(EngineMarker_Tests, TheMarkerNamesThisEngine) {
    ASSERT_NE(sgcl::detail::engine_identity(), nullptr);
#if !defined(_WIN32)
    const char* text = std::getenv(sgcl::detail::EngineMarkerName);
    ASSERT_NE(text, nullptr);
    sgcl::detail::EngineMarker m;
    ASSERT_TRUE(sgcl::detail::parse_engine_marker(text, m)) << text;
    EXPECT_EQ(m.address, (uint64_t)(uintptr_t)sgcl::detail::engine_identity());
    EXPECT_NE(m.nonce[1], 0u);
    EXPECT_TRUE(sgcl::detail::engine_alive(m));
#endif
}

// A marker of memory that holds another nonce, of an address the process
// cannot read, of none, is no engine alive; a text of another format is
// not read
TEST(EngineMarker_Tests, AStaleMarkerIsNoEngine) {
    sgcl::tracked_ptr<int> p = sgcl::make_tracked<int>(1);
    sgcl::detail::EngineMarker m;
    m.address = (uint64_t)(uintptr_t)sgcl::detail::engine_identity();
    ASSERT_NE(m.address, 0u);
#if !defined(_WIN32)
    ASSERT_TRUE(sgcl::detail::parse_engine_marker(std::getenv(sgcl::detail::EngineMarkerName), m));
#endif
    sgcl::detail::EngineMarker stale = m;
    stale.nonce[0] ^= 1;
    EXPECT_FALSE(sgcl::detail::engine_alive(stale));
    stale = m;
    stale.address = 8;   // the first page, never mapped
    EXPECT_FALSE(sgcl::detail::engine_alive(stale));
    stale = m;
    stale.address = 0;
    EXPECT_FALSE(sgcl::detail::engine_alive(stale));
    sgcl::detail::EngineMarker read;
    EXPECT_TRUE(sgcl::detail::parse_engine_marker("1:10:2:3", read));
    EXPECT_EQ(read.address, 0x10u);
    EXPECT_EQ(read.nonce[0], 2u);
    EXPECT_EQ(read.nonce[1], 3u);
    EXPECT_TRUE(sgcl::detail::parse_engine_marker("1:10:2:3:4", read));   // a field added later
    EXPECT_FALSE(sgcl::detail::parse_engine_marker(nullptr, read));
    EXPECT_FALSE(sgcl::detail::parse_engine_marker("", read));
    EXPECT_FALSE(sgcl::detail::parse_engine_marker("2:10:2:3", read));
    EXPECT_FALSE(sgcl::detail::parse_engine_marker("1:10:2", read));
    EXPECT_FALSE(sgcl::detail::parse_engine_marker("1:10:2:3x", read));
    EXPECT_FALSE(sgcl::detail::parse_engine_marker("1::2:3", read));
}
