//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// What the tests of the compress module share: the corpus (Go's test data
// in ~/Programming/oracles/go-compress, made data of the lengths at the
// edges), the system's zlib as the oracle both ways, the sinks that fail
// half-way, and the oracle programs run under a time cap (Go programs of
// a test's own text among them).
#pragma once

#include <tests/types.h>
#include <tests/common/capped_run.h>
#include <tests/common/temp_dir.h>
#include <tests/source_root.h>
#include <sgcl/compress/compress.h>

#include <zlib.h>

#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <csignal>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace compress_test {
    namespace compress = sgcl::compress;

    inline std::string oracle_path(const std::string& name) {
        return std::string(std::getenv("HOME")) + "/Programming/oracles/go-compress/" + name;
    }

    inline std::string read_oracle(const std::string& name) {
        std::ifstream is(oracle_path(name), std::ios::binary);
        std::stringstream ss;
        ss << is.rdbuf();
        return ss.str();
    }

    // The text the tests of sizes beside the reference libraries read: 2 MiB
    // of the repository's own pages, prose with code, frozen at one commit
    // (tools/compress_sample.py, DESIGN 1527), so that a margin moves only
    // with the compressors. Empty where the file is missing: the caller
    // asserts the size and names pages_sample_path()
    constexpr size_t PagesSampleSize = size_t(2) << 20;

    inline std::string pages_sample_path() {
        return std::string(source_root_text()) + "/tests/compress/data/pages.txt";
    }

    inline std::string pages_sample() {
        std::ifstream is(pages_sample_path(), std::ios::binary);
        std::stringstream ss;
        ss << is.rdbuf();
        return ss.str();
    }

    // 1 MiB of C++ source made the same way: the .cpp files of
    // src/compress, src/encoding and src/net at that commit, in path order,
    // of which the first 1 MiB is src/compress's alone (41 files, the last
    // cut); read by the tests of zstd's fast and adjacent levels and lzma's large
    // text. Empty where the file is missing: the caller asserts the size and
    // names source_sample_path()
    constexpr size_t SourceSampleSize = size_t(1) << 20;

    inline std::string source_sample_path() {
        return std::string(source_root_text()) + "/tests/compress/data/source.txt";
    }

    inline std::string source_sample() {
        std::ifstream is(source_sample_path(), std::ios::binary);
        std::stringstream ss;
        ss << is.rdbuf();
        return ss.str();
    }

    // A copy in a managed vector: the bytes have their owner, so a
    // function that keeps them (a parser whose result points into its
    // input) takes them as well as one that only reads them
    inline sgcl::vector<std::byte> bytes(const std::string& s) {
        return sgcl::vector<std::byte>(sgcl::from_range, sgcl::span<const std::byte>(reinterpret_cast<const std::byte*>(s.data()), s.size()));
    }

    inline std::string text(const sgcl::vector<std::byte>& v) {
        return std::string(reinterpret_cast<const char*>(v.data()), v.size());
    }

    // A writer that takes `room` bytes and then fails: EIO the first time,
    // ENOSPC every time after, so that a failure handed on is told from a
    // new one; `calls` counts the writes tried
    class failing_after final : public sgcl::io::mixin::writer<failing_after> {
    public:
        using families = sgcl::families<io::family::writer>;

    public:
        using sgcl::io::mixin::writer<failing_after>::write;
        using sgcl::io::mixin::writer<failing_after>::async_write;

        explicit failing_after(size_t room) : _room(room) {}

        sgcl::expected<size_t, sgcl::io::error> write(sgcl::span<const std::byte> data) {
            ++calls;
            if (failures || taken + data.size() > _room) {
                ++failures;
                return sgcl::unexpected<sgcl::io::error>(sgcl::io::error(sgcl::error_code(failures == 1 ? EIO : ENOSPC, std::system_category()), "write", "disk"));
            }
            taken += data.size();
            return data.size();
        }

        sgcl::async::task<sgcl::expected<size_t, sgcl::io::error>> async_write(sgcl::slice<const std::byte> data) {
            co_return write(data);
        }

        size_t taken = 0;
        int calls = 0;
        int failures = 0;

    private:
        size_t _room;
    };

    inline bool is_eio(const sgcl::io::error& e) {
        return e.code() == sgcl::error_code(EIO, std::system_category());
    }

    // A writer that keeps the bytes it takes, whole writes up to `room` of
    // them, and then refuses every write (EIO), counting the writes tried
    // after its first refusal: what a stream that failed half-way leaves in
    // its sink, and whether the writer touched the sink again
    class keeping_failing_after final : public sgcl::io::mixin::writer<keeping_failing_after> {
    public:
        using families = sgcl::families<io::family::writer>;

    public:
        using sgcl::io::mixin::writer<keeping_failing_after>::write;
        using sgcl::io::mixin::writer<keeping_failing_after>::async_write;

        explicit keeping_failing_after(size_t room) : _room(room) {}

        sgcl::expected<size_t, sgcl::io::error> write(sgcl::span<const std::byte> data) {
            if (refused || kept.size() + data.size() > _room) {
                calls_after += refused ? 1 : 0;
                refused = true;
                return sgcl::unexpected<sgcl::io::error>(sgcl::io::error(sgcl::error_code(EIO, std::system_category()), "write", "disk"));
            }
            kept.append(reinterpret_cast<const char*>(data.data()), data.size());
            return data.size();
        }

        sgcl::async::task<sgcl::expected<size_t, sgcl::io::error>> async_write(sgcl::slice<const std::byte> data) {
            co_return write(data);
        }

        std::string kept;
        bool refused = false;
        int calls_after = 0;

    private:
        size_t _room;
    };

    // The oracle programs' time cap: the tests' one helper
    // (tests/common/capped_run.h; DESIGN 1591, 1596)
    using sgcl_test::capped_command;
    using sgcl_test::capped_options;
    using sgcl_test::capped_run;
    using sgcl_test::run_capped;

    // Every program a compress test starts runs under the cap (DESIGN
    // 1604). The caps by the kind of work, generous nets and never the
    // assertion (RULES section 7, "Under load"): a probe for a program (a
    // version line, `command -v`) 30 s; one query of an oracle (a listing, a
    // test of an archive, a decompression) 120 s; a tool that makes or
    // unpacks an archive of a tree (7zz, bsdtar, zip, tar, gzip) 300 s; a
    // build of an oracle program 600 s
    inline constexpr unsigned probe_cap = 30;
    inline constexpr unsigned query_cap = 120;
    inline constexpr unsigned convert_cap = 300;
    inline constexpr unsigned build_cap = 600;

    // A run the cap ended is a dropped query: it fails the test with the
    // command and its cap and is never read as the program's answer
    inline bool dropped(const capped_run& r, const std::string& cmd, unsigned seconds) {
        if (r.capped) {
            ADD_FAILURE() << "a dropped query: " << cmd << " past its cap of " << seconds << " s";
        }
        return r.capped;
    }

    // A program run for its exit status alone, where std::system served:
    // 0 when it succeeded; its output dropped
    inline int run_status(const std::string& cmd, unsigned seconds, const capped_options& options = {}) {
        const capped_run r = run_capped(cmd, seconds, options);
        dropped(r, cmd, seconds);
        return r.status;
    }

    // A line of the shell's own (a pipeline, `a && b`) as one program
    // under the cap: `sh -c` with the line a word in single quotes, so the
    // shell and every process of the line are in the capped group
    inline std::string shell_line(const std::string& line) {
        std::string word = "'";
        for (char c : line) {
            word += c == '\'' ? std::string("'\\''") : std::string(1, c);
        }
        return "/bin/sh -c " + word + "'";
    }

    // A Go program of a test's own, its source the test's text (as tar's
    // Python oracle is): built once into a module of its own under the
    // run's temporary directory, offline (GOPROXY=off: the module cache as
    // it is, nothing fetched; GOTOOLCHAIN=local), `require` the module it
    // needs from the cache ("" for the standard library alone). Its path,
    // or "" with go's own words in `why` when Go or the module is not on
    // this machine
    struct go_built {
        std::string path;
        std::string why;
    };

    inline go_built build_go_program(const std::string& name, const std::string& source, const std::string& require) {
        go_built b;
        if (run_status(shell_line("command -v go"), probe_cap) != 0) {
            b.why = "no go on the path";
            return b;
        }
        const std::filesystem::path dir = sgcl_test::temp_root() / ("sgcl_go_" + name);
        std::filesystem::create_directories(dir);
        {
            std::ofstream(dir / "main.go") << source;
            std::ofstream(dir / "go.mod") << "module sgcl_" << name << "\n\ngo 1.21\n" << (require.empty() ? "" : "\nrequire " + require + "\n");
        }
        const std::string out = (dir / name).string();
        const capped_run r = run_capped("sh -c \"cd '" + dir.string() + "' && GOFLAGS=-mod=mod GOPROXY=off GOSUMDB=off GOTOOLCHAIN=local go build -o '" + out + "' . 2>&1\"", 600);
        if (r.status != 0) {
            b.why = r.capped ? "go build past its cap" : r.out;
            return b;
        }
        b.path = out;
        return b;
    }

    // A file of the run's temporary directory holding `data`, for an
    // oracle that reads a file: the same name written over on each call
    inline std::string oracle_input(const std::string& name, const std::string& data) {
        const std::filesystem::path p = sgcl_test::temp_root() / name;
        std::ofstream(p, std::ios::binary).write(data.data(), std::streamsize(data.size()));
        return p.string();
    }

    // Texts, random bytes, runs, and the lengths around the window and the match
    inline std::vector<std::pair<std::string, std::string>> corpus() {
        std::vector<std::pair<std::string, std::string>> c;
        for (auto f : {"compress/e.txt", "compress/gettysburg.txt", "compress/pi.txt", "flate/huffman-text.in", "flate/huffman-rand-1k.in"}) {
            c.push_back({f, read_oracle(f)});
        }
        std::mt19937 rng(7);
        std::string random(100000, 0);
        for (auto& ch : random) {
            ch = char(rng());
        }
        c.push_back({"random", random});
        c.push_back({"run", std::string(100000, 'a')});
        c.push_back({"empty", ""});
        c.push_back({"one", "x"});
        for (size_t n : {257, 258, 259, 32767, 32768, 32769, 65535, 65536, 65537}) {
            std::string t(n, 0);
            for (auto& ch : t) {
                ch = "abcab\n"[rng() % 6];
            }
            c.push_back({"len" + std::to_string(n), t});
        }
        return c;
    }

    // Large inputs of high-entropy bytes next to compressible ones (RULES
    // pitfall 13): the paths of a code whose lengths are all equal, or of a
    // code-length code of one symbol, are reached only by blocks whose
    // literals are near uniform over all 256 bytes and still worth coding,
    // which inputs of fuzzing's size never make. A hundred bytes of text
    // before 23 KB of noise (brotli wrote such a block's literal code, all
    // lengths 8, so that libbrotli and ours read it as corrupt: 2026-10-12);
    // 70 KB of noise twice (the second copy matches the first: a coded block
    // of uniform literals); noise between texts; text between noise.
    inline std::vector<std::pair<std::string, std::string>> mixed_inputs() {
        std::mt19937 rng(2026);
        auto noise = [&](size_t n) {
            std::string s(n, '\0');
            for (auto& c : s) {
                c = char(rng());
            }
            return s;
        };
        auto words = [&](size_t n) {
            static const char* w[] = {"the ", "noise ", "and ", "a ", "text ", "of ", "words, ", "block\n", "code ", "length "};
            std::string s;
            while (s.size() < n) {
                s += w[rng() % 10];
            }
            s.resize(n);
            return s;
        };
        std::vector<std::pair<std::string, std::string>> c;
        c.push_back({"text 100 + noise 23326", words(100) + noise(23326)});
        const std::string twice = noise(70000);
        c.push_back({"noise 70000 twice", twice + twice});
        c.push_back({"text + noise 66000 + text", words(20000) + noise(66000) + words(20000)});
        c.push_back({"noise + text + noise", noise(66000) + words(30000) + noise(40000)});
        return c;
    }

    // What a writer of type W makes of `plain` written 10000 bytes at a
    // time and closed; empty when a write or the close fails
    template<class W, class O>
    std::string written_in_pieces(const std::string& plain, const O& o) {
        sgcl::io::buffer sink;
        {
            W w(sink, o);
            for (size_t at = 0; at < plain.size(); at += 10000) {
                if (!w.write(bytes(plain.substr(at, 10000)))) {
                    return std::string();
                }
            }
            if (!w.close()) {
                return std::string();
            }
        }
        auto d = sink.data();
        return std::string(reinterpret_cast<const char*>(d.data()), d.size());
    }

    // zlib's inflate: windowBits -15 raw, 15 zlib, 31 gzip (every member)
    inline bool z_inflate(const std::string& in, int window_bits, std::string& out) {
        z_stream d{};
        inflateInit2(&d, window_bits);
        std::string buf(1 << 16, 0);
        out.clear();
        d.next_in = (Bytef*)in.data();
        d.avail_in = uInt(in.size());
        int st;
        for (;;) {
            d.next_out = (Bytef*)buf.data();
            d.avail_out = uInt(buf.size());
            st = inflate(&d, Z_NO_FLUSH);
            out.append(buf.data(), buf.size() - d.avail_out);
            if (st == Z_STREAM_END && window_bits == 31 && d.avail_in) {
                inflateReset(&d);
                continue;
            }
            if (st != Z_OK) {
                break;
            }
        }
        bool ok = st == Z_STREAM_END && d.avail_in == 0;
        inflateEnd(&d);
        return ok;
    }

    inline std::string z_deflate(const std::string& in, int level, int window_bits, int strategy = Z_DEFAULT_STRATEGY) {
        z_stream z{};
        deflateInit2(&z, level, Z_DEFLATED, window_bits, 8, strategy);
        std::string out(deflateBound(&z, uLong(in.size())) + 64, 0);
        z.next_in = (Bytef*)in.data();
        z.avail_in = uInt(in.size());
        z.next_out = (Bytef*)out.data();
        z.avail_out = uInt(out.size());
        deflate(&z, Z_FINISH);
        out.resize(z.total_out);
        deflateEnd(&z);
        return out;
    }

    // A reader over a string handing out at most `step` bytes a read
    struct dribble {
    public:
        using families = sgcl::families<io::family::reader>;

        std::string data;
        size_t step;
        size_t at = 0;

        sgcl::expected<size_t, sgcl::io::error> read(sgcl::span<std::byte> b) {
            size_t n = std::min({step, b.size(), data.size() - at});
            std::memcpy(b.data(), data.data() + at, n);
            at += n;
            return n;
        }
    };

    // A directory of its own for files an external tool (bsdtar) reads or
    // makes: under the system's temporary directory with a name no other
    // run takes, removed with everything in it when the test ends — never
    // in the working directory, which may be the repository's root
    class scratch_dir {
    public:
        explicit scratch_dir(const std::string& name) {
            static std::atomic<unsigned> counter{0};
            _path = sgcl_test::temp_root() /
                    (name + "-" + std::to_string(::getpid()) + "-" + std::to_string(counter++));
            std::filesystem::remove_all(_path);
            std::filesystem::create_directories(_path);
        }

        ~scratch_dir() {
            std::error_code ec;
            std::filesystem::remove_all(_path, ec);
        }

        scratch_dir(const scratch_dir&) = delete;
        scratch_dir& operator=(const scratch_dir&) = delete;

        const std::filesystem::path& path() const noexcept {
            return _path;
        }

    private:
        std::filesystem::path _path;
    };

    // An external tool, run in a directory: 7zz (7-Zip) and bsdtar
    // (libarchive), the oracles of the 7z tests; its exit status, its
    // output silenced
    inline bool tool_available(const std::string& probe) {
        return run_status(probe, probe_cap) == 0;
    }

    inline int run_in(const std::filesystem::path& dir, const std::string& command) {
        return run_status(command, convert_cap, {.dir = dir});
    }

    // 7-Zip's own program: `7zz` on the path, or Homebrew's
    inline const std::string& seven_zip() {
        static const std::string path = tool_available("7zz i") ? "7zz" : tool_available("/opt/homebrew/bin/7zz i") ? "/opt/homebrew/bin/7zz" : "";
        return path;
    }

    inline bool have_bsdtar() {
        static const bool yes = tool_available("bsdtar --version");
        return yes;
    }

    inline std::string slurp(const std::filesystem::path& f) {
        std::ifstream is(f, std::ios::binary);
        std::stringstream ss;
        ss << is.rdbuf();
        return ss.str();
    }

    // Archives the writers refuse to make: a name or a link's target that
    // leaves the directory (absolute, a ".." above the start, a '\'), which
    // extract refuses and its tests need (audit compress-enc 10). Written
    // with a stand-in, the bytes changed after.

    // In every ustar header of the archive whose field (the name at 0, the
    // link's target at 157; 100 bytes each) holds `from` exactly: `to`
    // there (at most 100 bytes), and the header's checksum made again. The
    // number of headers changed
    inline size_t tar_patch(std::string& tar, std::string_view from, std::string_view to, size_t field = 0) {
        size_t done = 0;
        for (size_t at = 0; at + 512 <= tar.size() && to.size() <= 100; at += 512) {
            if (tar.compare(at + 257, 5, "ustar") != 0) {
                continue;
            }
            std::string_view f(tar.data() + at + field, 100);
            f = f.substr(0, std::min(f.find('\0'), f.size()));
            if (f != from) {
                continue;
            }
            std::fill(tar.begin() + std::ptrdiff_t(at + field), tar.begin() + std::ptrdiff_t(at + field + 100), '\0');
            std::copy(to.begin(), to.end(), tar.begin() + std::ptrdiff_t(at + field));
            std::fill(tar.begin() + std::ptrdiff_t(at + 148), tar.begin() + std::ptrdiff_t(at + 156), ' ');
            unsigned sum = 0;
            for (size_t i = 0; i < 512; ++i) {
                sum += uint8_t(tar[at + i]);
            }
            char digits[8];
            std::snprintf(digits, sizeof digits, "%06o", sum);
            std::copy(digits, digits + 6, tar.begin() + std::ptrdiff_t(at + 148));
            tar[at + 154] = '\0';
            tar[at + 155] = ' ';
            ++done;
        }
        return done;
    }

    // An entry of sevenzip_by_hand: its name, its data (a link's target)
    struct SevenZipItem {
        std::string name;
        std::string data;
        bool symlink = false;
    };

    // A 7z archive made by hand (7zFormat.txt), for what the writer refuses
    // (a name that leaves the directory, a name through a link of the
    // archive): the entries' data one after another in one folder of the
    // Copy coder, a plain header with their names and POSIX attributes
    // (0644 a file, 0777 a link)
    inline std::string sevenzip_by_hand(const std::vector<SevenZipItem>& files) {
        auto num = [](std::string& o, uint64_t v) {   // a number below 2^14: one byte, or two
            if (v < 0x80) {
                o += char(v);
            } else {
                o += char(0x80 | (v >> 8));
                o += char(v & 0xFF);
            }
        };
        auto le = [](std::string& o, uint64_t v, int n) {
            for (int i = 0; i < n; ++i) {
                o += char(uint8_t(v >> (8 * i)));
            }
        };
        auto crc = [](const std::string& b) {
            return uint32_t(::crc32(0, reinterpret_cast<const Bytef*>(b.data()), uInt(b.size())));
        };
        std::string data;
        for (const auto& f : files) {
            data += f.data;
        }
        std::string h;
        h += '\x01';                                            // Header
        h += '\x04';                                            // MainStreamsInfo
        h += '\x06';                                            // PackInfo: at 0, one packed stream
        num(h, 0);
        num(h, 1);
        h += '\x09';
        num(h, data.size());
        h += '\x00';
        h += '\x07';                                            // UnPackInfo: one folder, in the header
        h += '\x0B';
        num(h, 1);
        h += '\x00';
        num(h, 1);                                              // one coder: an id of one byte, 0 (Copy)
        h += '\x01';
        h += '\x00';
        h += '\x0C';
        num(h, data.size());
        h += '\x00';
        h += '\x08';                                            // SubStreamsInfo: the entries in the folder
        h += '\x0D';
        num(h, files.size());
        h += '\x09';
        for (size_t i = 0; i + 1 < files.size(); ++i) {
            num(h, files[i].data.size());
        }
        h += '\x00';
        h += '\x00';                                            // the end of MainStreamsInfo
        h += '\x05';                                            // FilesInfo
        num(h, files.size());
        std::string names(1, '\0');                            // the names, UTF-16LE, each ended by a 0; not external
        for (const auto& f : files) {
            for (char c : f.name) {
                names += c;
                names += '\0';
            }
            names += std::string(2, '\0');
        }
        h += '\x11';
        num(h, names.size());
        h += names;
        std::string attributes("\x01\x00", 2);                // all defined, not external
        for (const auto& f : files) {
            le(attributes, 0x8000u | uint32_t(f.symlink ? 0120777u : 0100644u) << 16, 4);
        }
        h += '\x15';
        num(h, attributes.size());
        h += attributes;
        h += '\x00';                                            // the end of FilesInfo
        h += '\x00';                                            // the end of Header
        std::string tail;
        le(tail, data.size(), 8);
        le(tail, h.size(), 8);
        le(tail, crc(h), 4);
        std::string out("7z\xBC\xAF\x27\x1C\x00\x04", 8);
        le(out, crc(tail), 4);
        return out + tail + data + h;
    }

    // Every `from` in a zip archive (a name: in its local header and in its
    // central record) made `to`, of the same length: the records carry the
    // name's length, and no checksum covers it. The number of places changed
    inline size_t zip_rename(std::string& zip, std::string_view from, std::string_view to) {
        if (from.size() != to.size() || from.empty()) {
            return 0;
        }
        size_t done = 0;
        for (size_t at = zip.find(from); at != std::string::npos; at = zip.find(from, at + from.size())) {
            std::copy(to.begin(), to.end(), zip.begin() + std::ptrdiff_t(at));
            ++done;
        }
        return done;
    }

    // The bytes of a 7z open's header block while this lives: the next
    // header read, a packed header's output (plain memory grown by realloc,
    // which memory_meter counts only under a sanitizer; the library reports
    // each size through sevenzip::detail::header_block_test_hook). peak():
    // the largest size the block took; allocated(): every size it took,
    // summed. One meter at a time; the open may run on a worker (a task)
    class SevenzipHeaderBlocks {
    public:
        SevenzipHeaderBlocks() noexcept {
            _peak.store(0);
            _allocated.store(0);
            compress::sevenzip::detail::header_block_test_hook.store(&_on);
        }

        ~SevenzipHeaderBlocks() {
            compress::sevenzip::detail::header_block_test_hook.store(nullptr);
        }

        SevenzipHeaderBlocks(const SevenzipHeaderBlocks&) = delete;
        SevenzipHeaderBlocks& operator=(const SevenzipHeaderBlocks&) = delete;

        size_t peak() const noexcept {
            return _peak.load();
        }

        size_t allocated() const noexcept {
            return _allocated.load();
        }

    private:
        static void _on(size_t n) noexcept {
            _allocated.fetch_add(n);
            size_t p = _peak.load();
            while (p < n && !_peak.compare_exchange_weak(p, n)) {
            }
        }

        static inline std::atomic<size_t> _peak{0};
        static inline std::atomic<size_t> _allocated{0};
    };

    // Bytes of the header block per unit of input, peak and allocated, as
    // memory_linearity measures the meter's: in(n) and in(4n) opened by f,
    // the growth between them over 3n units (0 where it shrinks)
    struct BlockPerUnit {
        double peak = 0;
        double allocated = 0;
        size_t peak_at_n = 0;
        size_t peak_at_4n = 0;
    };

    template<class In, class F>
    BlockPerUnit sevenzip_block_per_unit(In in, F f, size_t n) {
        auto at = [&](size_t k) {
            auto input = in(k);
            SevenzipHeaderBlocks b;
            (void)f(input);
            return std::pair<size_t, size_t>(b.peak(), b.allocated());
        };
        auto a = at(n);
        auto b = at(4 * n);
        auto per = [&](size_t x, size_t y) {
            return y > x ? double(y - x) / double(3 * n) : 0.0;
        };
        return {per(a.first, b.first), per(a.second, b.second), a.first, b.first};
    }
}
