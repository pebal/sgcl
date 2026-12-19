//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// stacktrace (sgcl/core/stacktrace.h). The expected values: the lines the
// sources record at their calls (__LINE__), and the oracles run as
// programs: Apple's atos (the debug map and the dSYM), llvm-symbolizer and
// dwarfdump --lookup (the dSYM), llvm-dwarfdump --debug-line (the line
// programs of object files of every kind the reader takes, row by row).
#include <tests/types.h>
#include <tests/common/memory_meter.h>
#include <tests/stacktrace/chain.h>
#include <src/core/stacktrace/dwarf.h>
#include <src/core/stacktrace/object_file.h>
#include <sgcl/compress/compress.h>   // compress's zlib and zstd linked into the reader (stacktrace_hooks)
#include <tests/helper_path.h>
#include <tests/source_root.h>

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#if !defined(_WIN32)
#include <tests/common/capped_run.h>
#include <dlfcn.h>
#endif

using namespace stacktrace_test;
namespace dw = sgcl::detail::dwarf;
namespace obj = sgcl::detail::object;

namespace {
    std::string str(const sgcl::string& s) {
        return std::string(std::string_view(s));
    }

#if !defined(_WIN32)
    // A command's standard output (an oracle run as a program), under the
    // tests' time cap (tests/common/capped_run.h; DESIGN 1604): 120 s a
    // query, a net; a run the cap ended fails the test as a dropped query
    // and gives nothing
    std::string run(const std::string& command) {
        constexpr unsigned Cap = 120;
        sgcl_test::capped_run r = sgcl_test::run_capped(command, Cap);
        if (r.capped) {
            ADD_FAILURE() << "a dropped query: " << command << " past its cap of " << Cap << " s";
            return std::string();
        }
        return std::move(r.out);
    }
#endif

    bool ends_with(const std::string& s, const std::string& tail) {
        return s.size() >= tail.size() && s.compare(s.size() - tail.size(), tail.size(), tail) == 0;
    }

    std::vector<uint8_t> read_bytes(const std::string& path) {
        std::ifstream in(path, std::ios::binary);
        return std::vector<uint8_t>(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }

    // The frames of a chain: their lines and the image's load address, read
    // back by atos (Apple) from the debug map of this program
    void check_chain(const Captured& c, const char* file) {
        ASSERT_GE(c.trace.size(), 3u);
        for (int i = 0; i < 3; ++i) {
            const auto e = c.trace[size_t(i)];
            EXPECT_TRUE(bool(e));
            EXPECT_EQ(int(e.source_line()), c.lines[i]) << "frame " << i;
            EXPECT_TRUE(ends_with(str(e.source_file()), file)) << str(e.source_file());
        }
        EXPECT_NE(str(c.trace[0].description()).find("leaf"), std::string::npos) << str(c.trace[0].description());
        EXPECT_NE(str(c.trace[1].description()).find("middle"), std::string::npos) << str(c.trace[1].description());
        EXPECT_NE(str(c.trace[2].description()).find("chain"), std::string::npos) << str(c.trace[2].description());
    }
}

TEST(Stacktrace, Layout) {
    static_assert(sizeof(sgcl::stacktrace) == sizeof(void*));
    static_assert(sizeof(sgcl::stacktrace_entry) == sizeof(uintptr_t));
    static_assert(std::is_trivially_copyable_v<sgcl::stacktrace_entry>);
    static_assert(std::random_access_iterator<sgcl::stacktrace::const_iterator>);
    SUCCEED();
}

// Empty traces and entries at their boundaries
TEST(Stacktrace, Empty) {
    const sgcl::stacktrace none;
    EXPECT_TRUE(none.empty());
    EXPECT_EQ(none.size(), 0u);
    EXPECT_EQ(none.begin(), none.end());
    EXPECT_FALSE(bool(none[0]));
    EXPECT_THROW((void)none.at(0), sgcl::out_of_range);
    EXPECT_EQ(str(none.to_string()), "");
    const sgcl::stacktrace_entry e;
    EXPECT_FALSE(bool(e));
    EXPECT_EQ(e.native_handle(), 0u);
    EXPECT_EQ(str(e.description()), "");
    EXPECT_EQ(str(e.source_file()), "");
    EXPECT_EQ(e.source_line(), 0u);
    EXPECT_EQ(str(e.image()), "");
    EXPECT_TRUE(none == sgcl::stacktrace());
    // nothing asked, nothing taken; more skipped than there are frames
    EXPECT_TRUE(sgcl::stacktrace::current(0, 0).empty());
    EXPECT_TRUE(sgcl::stacktrace::current(100000).empty());
}

TEST(Stacktrace, Depth) {
    const auto all = sgcl::stacktrace::current(0, 100000);   // clamped to 1024
    EXPECT_GT(all.size(), 2u);
    EXPECT_LE(all.size(), 1024u);
    const auto two = sgcl::stacktrace::current(0, 2);
    ASSERT_EQ(two.size(), 2u);
    // skip: the same frames, the first ones left out
    const auto skipped = sgcl::stacktrace::current(1, 3);
    ASSERT_EQ(skipped.size(), 3u);
    EXPECT_EQ(skipped[0], all[1]);
    EXPECT_EQ(skipped[1], all[2]);
    EXPECT_THROW((void)two.at(2), sgcl::out_of_range);
    EXPECT_EQ(two.at(1), two[1]);
    // copies share the frames; equality is the frames'
    const sgcl::stacktrace copy = two;
    EXPECT_TRUE(copy == two);
    EXPECT_FALSE(copy == all);
    // the iterators walk the entries
    size_t n = 0;
    for (const auto e : all) {
        EXPECT_EQ(e, all[n++]);
    }
    EXPECT_EQ(n, all.size());
    EXPECT_EQ(all.end() - all.begin(), ptrdiff_t(all.size()));
    EXPECT_EQ(all.begin()[1], all[1]);
    // entries order by address
    EXPECT_EQ(all[0] <=> all[0], std::strong_ordering::equal);
}

// The lines, files and names of the chains of DWARF 5 and DWARF 4 (the
// debug map of this program: its object files, read with their relocations)
TEST(Stacktrace, ChainDwarf5) {
    Captured c;
    chain5(c);
    check_chain(c, "chain_dwarf5.cpp");
}

TEST(Stacktrace, ChainDwarf4) {
    Captured c;
    chain4(c);
    check_chain(c, "chain_dwarf4.cpp");
}

#if defined(__APPLE__)
// The same frames read by atos from the program's debug map (the call:
// the return address less one), file and line one by one
TEST(Stacktrace, AgainstAtos) {
    Captured c;
    chain5(c);
    Dl_info info;
    ASSERT_TRUE(::dladdr(reinterpret_cast<void*>(c.trace[0].native_handle()), &info));
    const auto hex = [](uintptr_t v) {
        char b[32];
        std::snprintf(b, sizeof b, "0x%llx", static_cast<unsigned long long>(v));
        return std::string(b);
    };
    std::string command = "/usr/bin/atos -o '" + std::string(info.dli_fname) + "' -l " + hex(uintptr_t(info.dli_fbase));
    for (int i = 0; i < 3; ++i) {
        command += " " + hex(c.trace[size_t(i)].native_handle() - 1);
    }
    const std::string out = run(command + " 2>/dev/null");
    std::istringstream lines(out);
    std::string line;
    for (int i = 0; i < 3; ++i) {
        ASSERT_TRUE(std::getline(lines, line)) << out;
        // "name (in image) (file.cpp:N)"
        const auto open = line.rfind('(');
        const auto colon = line.rfind(':');
        ASSERT_NE(open, std::string::npos) << line;
        ASSERT_NE(colon, std::string::npos) << line;
        const std::string file = line.substr(open + 1, colon - open - 1);
        const int number = std::atoi(line.c_str() + colon + 1);
        EXPECT_EQ(int(c.trace[size_t(i)].source_line()), number) << line;
        EXPECT_TRUE(ends_with(str(c.trace[size_t(i)].source_file()), file)) << line;
    }
}
#endif

// The image: this program's path, the one dladdr names
TEST(Stacktrace, Image) {
    Captured c;
    chain5(c);
    const std::string image = str(c.trace[0].image());
    EXPECT_FALSE(image.empty());
#if !defined(_WIN32)
    Dl_info info;
    ASSERT_TRUE(::dladdr(reinterpret_cast<void*>(&chain5), &info));
    EXPECT_EQ(image, std::string(info.dli_fname));
#endif
}

// "#0 0x... name at file:line" a line per frame
TEST(Stacktrace, ToString) {
    Captured c;
    chain5(c);
    const std::string text = str(c.trace.to_string());
    std::istringstream lines(text);
    std::string first;
    ASSERT_TRUE(std::getline(lines, first));
    EXPECT_EQ(first.rfind("#0 0x", 0), 0u) << first;
    EXPECT_NE(first.find("leaf5"), std::string::npos) << first;
    EXPECT_TRUE(ends_with(first, "chain_dwarf5.cpp:" + std::to_string(c.lines[0]))) << first;
    size_t count = 1;
    for (std::string l; std::getline(lines, l);) {
        EXPECT_EQ(l.rfind("#" + std::to_string(count) + " 0x", 0), 0u) << l;
        ++count;
    }
    EXPECT_EQ(count, c.trace.size());
}

// Another thread's frames: its own stack (the walk stays inside it)
TEST(Stacktrace, OtherThread) {
    Captured c;
    std::thread t([&] { chain5(c); });
    t.join();
    check_chain(c, "chain_dwarf5.cpp");
}

#if !defined(_WIN32)
// A frame of a shared library built with -g (its own debug map)
TEST(Stacktrace, SharedLibrary) {
    void* h = ::dlopen(helper_path(SGCL_STACKTRACE_LIBRARY_CASE), RTLD_NOW | RTLD_LOCAL);
    ASSERT_NE(h, nullptr) << ::dlerror();
    using Case = int (*)(void (*)(void*), void*, int*);
    auto run_case = reinterpret_cast<Case>(::dlsym(h, "stacktrace_library_case"));
    ASSERT_NE(run_case, nullptr);
    sgcl::stacktrace trace;
    int line = 0;
    run_case([](void* arg) { *static_cast<sgcl::stacktrace*>(arg) = sgcl::stacktrace::current(); }, &trace, &line);
    ASSERT_GE(trace.size(), 2u);
    // the library's frame: after the callback's (one, or two in a debug
    // build, where the lambda's conversion to a function adds a frame)
    sgcl::stacktrace_entry e;
    for (const auto f : trace) {
        if (str(f.image()).find("stacktrace_library_case") != std::string::npos) {
            e = f;
            break;
        }
    }
    ASSERT_TRUE(bool(e));
    EXPECT_EQ(int(e.source_line()), line);
    EXPECT_TRUE(ends_with(str(e.source_file()), "library_case.cpp")) << str(e.source_file());
    EXPECT_NE(str(e.image()).find("stacktrace_library_case"), std::string::npos) << str(e.image());
    EXPECT_NE(str(e.description()).find("stacktrace_library_case"), std::string::npos) << str(e.description());
    trace = sgcl::stacktrace();
    ::dlclose(h);
}
#endif

#if defined(__APPLE__)
// A program with a dSYM: what the library read in it against the lines
// its source recorded, atos, llvm-symbolizer and dwarfdump --lookup on the
// dSYM
TEST(Stacktrace, DsymCase) {
    const std::string exe = helper_path(SGCL_STACKTRACE_DSYM_CASE);
    const std::string out = run("'" + exe + "'");
    std::istringstream lines(out);
    std::string line;
    int frames = 0;
    while (std::getline(lines, line)) {
        // address|recorded line|description|file|line
        std::vector<std::string> f;
        std::stringstream fields(line);
        for (std::string x; std::getline(fields, x, '|');) {
            f.push_back(x);
        }
        ASSERT_EQ(f.size(), 5u) << line;
        EXPECT_EQ(f[1], f[4]) << line;   // the library's line is the recorded one
        EXPECT_TRUE(ends_with(f[3], "dsym_case.cpp")) << line;
        const std::string atos = run("/usr/bin/atos -o '" + exe + "' " + f[0] + " 2>/dev/null");
        EXPECT_NE(atos.find("dsym_case.cpp:" + f[4] + ")"), std::string::npos) << atos;
#if defined(SGCL_LLVM_DWARFDUMP)
        std::string symbolizer = SGCL_LLVM_DWARFDUMP;
        symbolizer.replace(symbolizer.rfind("llvm-dwarfdump"), 14, "llvm-symbolizer");
        const std::string sym = run("'" + symbolizer + "' --obj='" + exe + "' " + f[0] + " 2>/dev/null");
        EXPECT_NE(sym.find("dsym_case.cpp:" + f[4] + ":"), std::string::npos) << sym;
#endif
        const std::string dd = run("/usr/bin/dwarfdump --lookup=" + f[0] + " '" + exe + ".dSYM' 2>/dev/null");
        EXPECT_NE(dd.find("line " + f[4]), std::string::npos) << dd;
        ++frames;
    }
    EXPECT_EQ(frames, 2) << out;
}
#endif

#if defined(SGCL_STACKTRACE_OBJECTS)
namespace {
    struct DumpRow {
        uint64_t address;
        uint32_t line;
        uint32_t file;
        bool end;
    };

    // llvm-dwarfdump --debug-line's rows, every line table of the file in order
    std::vector<DumpRow> dump_rows(const std::string& path) {
        const std::string out = run("'" + std::string(SGCL_LLVM_DWARFDUMP) + "' --debug-line '" + path + "' 2>/dev/null");
        std::vector<DumpRow> rows;
        std::istringstream in(out);
        for (std::string line; std::getline(in, line);) {
            if (line.rfind("0x", 0) != 0 || line.size() < 20) {
                continue;
            }
            std::istringstream f(line);
            std::string address;
            uint32_t l, column, file;
            f >> address >> l >> column >> file;
            if (!f) {
                continue;
            }
            rows.push_back({std::stoull(address, nullptr, 16), l, file, line.find("end_sequence") != std::string::npos});
        }
        return rows;
    }

    // The library's rows of every unit's line table, in the same order
    std::vector<DumpRow> our_rows(const std::string& path, std::vector<std::string>* files = nullptr) {
        const std::vector<uint8_t> bytes = read_bytes(path);
        const obj::File f = obj::read_file({bytes.data(), bytes.size()}, obj::host_cpu());
        EXPECT_NE(int(f.kind), int(obj::Kind::none)) << path;
        dw::Sections s;
        std::vector<dw::Relocation> relocations;
        std::vector<obj::OwnedSection> owned;
        EXPECT_TRUE(obj::dwarf_sections(f, s, relocations, owned, obj::library_inflate())) << path;
        std::vector<dw::Unit> units;
        std::vector<dw::Range> ranges;
        dw::Budget budget{1 << 24};
        EXPECT_TRUE(dw::read_units(s, units, ranges, budget)) << path;
        std::vector<DumpRow> rows;
        for (const auto& u : units) {
            dw::LineTable t;
            dw::Budget b{1 << 24};
            EXPECT_TRUE(dw::read_line_table(s, u.line_offset, &u, t, b)) << path;
            for (const auto& r : t.rows) {
                rows.push_back({r.address, r.line, r.file, r.file == dw::EndFile});
            }
            if (files) {
                for (uint32_t i = 0; i < t.files.size() + 1; ++i) {
                    files->push_back(dw::file_path(t, i, u.comp_dir));
                }
            }
        }
        return rows;
    }

    void same_rows(const std::string& name) {
        const std::string path = std::string(helper_path(SGCL_STACKTRACE_OBJECTS)) + "/" + name;
        const auto want = dump_rows(path);
        std::vector<std::string> files;
        const auto got = our_rows(path, &files);
        ASSERT_GT(want.size(), 4u) << path;
        ASSERT_EQ(got.size(), want.size()) << path;
        for (size_t i = 0; i < got.size(); ++i) {
            EXPECT_EQ(got[i].address, want[i].address) << path << " row " << i;
            EXPECT_EQ(got[i].end, want[i].end) << path << " row " << i;
            if (!want[i].end) {
                EXPECT_EQ(got[i].line, want[i].line) << path << " row " << i;
                EXPECT_EQ(got[i].file, want[i].file) << path << " row " << i;
            }
        }
        bool sample = false;
        for (const auto& f : files) {
            sample = sample || ends_with(f, "tests/stacktrace/cases/elf_sample.cpp");
        }
        EXPECT_TRUE(sample) << path;
    }
}

// The line programs of object files of every kind the reader takes against
// llvm-dwarfdump's rows: ELF (x86-64, aarch64; DWARF 4 and 5; relocations
// from .rela sections; compressed with zlib and zstd) and Mach-O (arm64,
// DWARF 4 and 5, relocations of the object)
TEST(StacktraceReader, ElfX86Dwarf5) {
    same_rows("sample_x86_64-linux-gnu_dwarf5.o");
}

TEST(StacktraceReader, ElfX86Dwarf4) {
    same_rows("sample_x86_64-linux-gnu_dwarf4.o");
}

TEST(StacktraceReader, ElfAarch64Dwarf5) {
    same_rows("sample_aarch64-linux-gnu_dwarf5.o");
}

TEST(StacktraceReader, ElfCompressedZlib) {
    same_rows("sample_x86_64-linux-gnu_dwarf5_zlib.o");
}

TEST(StacktraceReader, ElfCompressedZstd) {
    same_rows("sample_x86_64-linux-gnu_dwarf5_zstd.o");
}

TEST(StacktraceReader, MachODwarf5) {
    same_rows("sample_arm64-apple-macos13_dwarf5.o");
}

TEST(StacktraceReader, MachODwarf4) {
    same_rows("sample_arm64-apple-macos13_dwarf4.o");
}

// core's reader names no decoder (RULES §4 "Placement"): compress installs
// its zlib and zstd when a program links it (compress.h, included here).
// Without them a compressed section is not read, as for a program that
// does not link compress: no section, no lines from it; with them back, the
// same file reads as llvm-dwarfdump does
TEST(StacktraceReader, ElfCompressedWithoutCompress) {
    const obj::SectionDecompress installed = obj::section_decompress();
    ASSERT_NE(installed, nullptr) << "compress.h links the decoders";
    const std::string path = std::string(helper_path(SGCL_STACKTRACE_OBJECTS)) + "/sample_x86_64-linux-gnu_dwarf5_zlib.o";
    const std::vector<uint8_t> bytes = read_bytes(path);
    const obj::File f = obj::read_file({bytes.data(), bytes.size()}, obj::host_cpu());
    ASSERT_NE(int(f.kind), int(obj::Kind::none));
    obj::set_section_decompress(nullptr);
    dw::Sections s;
    std::vector<dw::Relocation> relocations;
    std::vector<obj::OwnedSection> owned;
    (void)obj::dwarf_sections(f, s, relocations, owned, obj::library_inflate());
    obj::set_section_decompress(installed);
    EXPECT_EQ(s.info.size, 0u);
    EXPECT_EQ(s.line.size, 0u);
    EXPECT_TRUE(owned.empty());
    same_rows("sample_x86_64-linux-gnu_dwarf5_zlib.o");
}

// The units' ranges hold the functions' addresses
TEST(StacktraceReader, UnitRanges) {
    const std::string path = std::string(helper_path(SGCL_STACKTRACE_OBJECTS)) + "/sample_x86_64-linux-gnu_dwarf5.o";
    const std::vector<uint8_t> bytes = read_bytes(path);
    const obj::File f = obj::read_file({bytes.data(), bytes.size()}, obj::host_cpu());
    dw::Sections s;
    std::vector<dw::Relocation> relocations;
    std::vector<obj::OwnedSection> owned;
    ASSERT_TRUE(obj::dwarf_sections(f, s, relocations, owned, obj::library_inflate()));
    std::vector<dw::Unit> units;
    std::vector<dw::Range> ranges;
    dw::Budget budget{1 << 24};
    ASSERT_TRUE(dw::read_units(s, units, ranges, budget));
    ASSERT_EQ(units.size(), 1u);
    EXPECT_EQ(units[0].version, 5u);
    EXPECT_TRUE(ends_with(std::string(units[0].name), "elf_sample.cpp"));
    ASSERT_FALSE(ranges.empty());
    for (size_t i = 1; i < ranges.size(); ++i) {
        EXPECT_LE(ranges[i - 1].high, ranges[i].low);   // sorted, no overlap
    }
}
#endif

namespace {
    // A line program of n rows (DWARF 4, one file, one sequence): each row a
    // special opcode, then the sequence's end
    std::vector<uint8_t> program(size_t n) {
        std::vector<uint8_t> p;
        const auto u32 = [&](uint32_t v) {
            for (int i = 0; i < 4; ++i) {
                p.push_back(uint8_t(v >> (8 * i)));
            }
        };
        u32(0);                // the length, set below
        p.push_back(4);        // version 4
        p.push_back(0);
        const size_t header_length_at = p.size();
        u32(0);                // the header's length, set below
        const size_t header_start = p.size();
        p.insert(p.end(), {1, 1, 1, uint8_t(int8_t(-5)), 14, 13});   // min length, max ops, is_stmt, line_base, line_range, opcode_base
        p.insert(p.end(), {0, 1, 1, 1, 1, 0, 0, 0, 1, 0, 0, 1});      // the standard opcodes' lengths
        p.push_back(0);        // no include directories
        p.insert(p.end(), {'a', '.', 'c', 0, 0, 0, 0});              // one file
        p.push_back(0);
        const auto header_length = uint32_t(p.size() - header_start);
        for (int i = 0; i < 4; ++i) {
            p[header_length_at + size_t(i)] = uint8_t(header_length >> (8 * i));
        }
        p.insert(p.end(), {0, 9, 2, 0, 0x10, 0, 0, 0, 0, 0, 0});   // set_address 0x1000
        for (size_t i = 0; i < n; ++i) {
            p.push_back(uint8_t(13 + 5 + 14 * 1));   // a special opcode: address + 1, line + 0
        }
        p.insert(p.end(), {0, 1, 1});   // end_sequence
        const auto length = uint32_t(p.size() - 4);
        for (int i = 0; i < 4; ++i) {
            p[size_t(i)] = uint8_t(length >> (8 * i));
        }
        return p;
    }
}

// A line table keeps 16 bytes a row (the row: an address, a file, a line;
// shrink_to_fit drops the doubling's spare) and holds at most three times
// that at the peak (a doubling vector holds its old rows and the new ones at
// the copy: a capacity of c and of 2c for 2c rows at most); allocated in
// all at most five times (the doublings add up to twice the last capacity,
// which is at most twice the rows, and shrink_to_fit copies the rows once)
TEST(StacktraceReader, MemoryPerRow) {
    const auto table = [](const std::vector<uint8_t>& bytes) {
        dw::Sections s;
        s.line = {bytes.data(), bytes.size()};
        dw::LineTable t;
        dw::Budget b{uint64_t(1) << 40};
        const bool ok = dw::read_line_table(s, 0, nullptr, t, b);
        return ok ? t.rows.size() : size_t(0);
    };
    EXPECT_EQ(table(program(1000)), 1001u);   // 1000 rows and the end
    EXPECT_MEMORY_LINEAR([](size_t n) { return program(n); }, table,
                         memory_linearity::Options{.n = 20000, .peak_per_unit = 3 * 16 + 1, .allocated_per_unit = 5 * 16 + 1,
                                                   .which = memory_linearity::memory::unmanaged});
}

// The work of a line program is bounded by its bytes: a program that loops
// on nothing ends at the budget, its sequence never ended dropped
TEST(StacktraceReader, Refusals) {
    dw::Sections s;
    dw::LineTable t;
    dw::Budget b{1 << 20};
    EXPECT_FALSE(dw::read_line_table(s, 0, nullptr, t, b));   // no section
    std::vector<uint8_t> p = program(10);
    p.resize(p.size() - 3);   // no end_sequence
    const auto length = uint32_t(p.size() - 4);
    for (int i = 0; i < 4; ++i) {
        p[size_t(i)] = uint8_t(length >> (8 * i));
    }
    s.line = {p.data(), p.size()};
    dw::LineTable u;
    EXPECT_TRUE(dw::read_line_table(s, 0, nullptr, u, b));
    EXPECT_TRUE(u.rows.empty());
    // a length past the section
    std::vector<uint8_t> q = program(4);
    q[0] = 0xff;
    q[1] = 0xff;
    s.line = {q.data(), q.size()};
    dw::LineTable v;
    EXPECT_FALSE(dw::read_line_table(s, 0, nullptr, v, b));
    // an object file that is not one
    uint8_t junk[64] = {0xcf, 0xfa, 0xed, 0xfe};   // a Mach-O header whose commands run past the file
    junk[16] = 5;
    junk[20] = 0xe8;
    junk[21] = 3;
    EXPECT_EQ(int(obj::read_file({junk, sizeof junk}, obj::host_cpu()).kind), int(obj::Kind::none));
}

// The fuzzing's findings (tests/core/fuzz/seeds/*/regression-*): a line
// program that ends early (its budget, a bad extended opcode) still sorts the
// sequences it ended; an ELF section that does not lie in the file is taken
// with no bytes and no offset past the file
TEST(StacktraceReader, FuzzRegressions) {
    const std::string seeds = std::string(source_root_text()) + "/tests/core/fuzz/seeds/";
    const std::vector<uint8_t> line = read_bytes(seeds + "dwarf_line/regression-unsorted-on-early-end");
    ASSERT_GT(line.size(), 1u);
    dw::Sections s;
    s.line = {line.data() + 1, line.size() - 1};   // the harness's first byte chooses no unit and offset 0
    dw::LineTable t;
    dw::Budget b{16 * line.size()};
    EXPECT_FALSE(dw::read_line_table(s, 0, nullptr, t, b));
    ASSERT_GE(t.sequences.size(), 2u);
    for (size_t i = 1; i < t.sequences.size(); ++i) {
        EXPECT_LE(t.sequences[i - 1].low, t.sequences[i].low);
    }
    // a fat file whose slice is the fat file itself: read once, not again
    // and again (it overflowed the stack)
    const std::vector<uint8_t> fat = read_bytes(seeds + "object_file/regression-fat-names-itself");
    EXPECT_EQ(int(obj::read_file({fat.data(), fat.size()}, obj::host_cpu()).kind), int(obj::Kind::none));
    for (const char* name : {"object_file/regression-elf-section-outside", "object_file/regression-macho-zerofill-offset"}) {
        const std::vector<uint8_t> bytes = read_bytes(seeds + name);
        for (uint32_t cpu : {obj::CpuArm64, obj::CpuX86_64}) {
            const obj::File f = obj::read_file({bytes.data(), bytes.size()}, cpu);
            for (const auto& sec : f.sections) {
                EXPECT_LE(sec.offset, f.bytes.size) << name;
                EXPECT_LE(sec.size, f.bytes.size - sec.offset) << name;
            }
        }
    }
}

// Threads reading frames at once: the images' cache under its lock gives
// each the same answers (TSan: no race)
TEST(Stacktrace, ThreadsAtOnce) {
    Captured c;
    chain5(c);
    const std::string file = str(c.trace[0].source_file());
    const uint32_t line = c.trace[0].source_line();
    std::atomic<int> wrong = 0;
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t) {
        threads.emplace_back([&] {
            for (int i = 0; i < 50; ++i) {
                Captured mine;
                chain5(mine);
                if (str(mine.trace[0].source_file()) != file || mine.trace[0].source_line() != line
                    || str(c.trace[1].description()).find("middle") == std::string::npos) {
                    ++wrong;
                }
            }
        });
    }
    for (auto& t : threads) {
        t.join();
    }
    EXPECT_EQ(wrong.load(), 0);
}
