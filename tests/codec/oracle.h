//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The oracles of the codec tests: tools/codec_oracle.c (the reference C
// libraries: libpng from Homebrew, SGCL_LIBPNG_ROOT to point elsewhere) and
// tools/codec_oracle.go (Go's image packages), each built once per run into
// the temporary directory and run per file. Both write the same form: "W H
// D", then the pixels RGBA at D bits a channel, 16-bit ones big-endian. A
// test whose oracle cannot be built is skipped.
#pragma once

#include <tests/codec/common.h>
#include <tests/common/capped_run.h>
#include <tests/source_root.h>

#include <sys/wait.h>

#include <atomic>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <string>

namespace codec_test {
    inline std::filesystem::path repository_root() {
        return source_root();
    }

    inline std::string libpng_root() {
        if (const char* r = std::getenv("SGCL_LIBPNG_ROOT")) {
            return r;
        }
        for (const char* r : {"/opt/homebrew/opt/libpng", "/usr/local/opt/libpng"}) {
            if (std::filesystem::exists(std::string(r) + "/include/png.h")) {
                return r;
            }
        }
        return "";
    }

    // libjpeg-turbo from Homebrew, SGCL_LIBJPEG_ROOT to point elsewhere
    inline std::string libjpeg_root() {
        if (const char* r = std::getenv("SGCL_LIBJPEG_ROOT")) {
            return r;
        }
        for (const char* r : {"/opt/homebrew/opt/jpeg-turbo", "/usr/local/opt/jpeg-turbo"}) {
            if (std::filesystem::exists(std::string(r) + "/include/jpeglib.h")) {
                return r;
            }
        }
        return "";
    }

    // giflib from Homebrew, SGCL_GIFLIB_ROOT to point elsewhere
    inline std::string giflib_root() {
        if (const char* r = std::getenv("SGCL_GIFLIB_ROOT")) {
            return r;
        }
        for (const char* r : {"/opt/homebrew/opt/giflib", "/usr/local/opt/giflib"}) {
            if (std::filesystem::exists(std::string(r) + "/include/gif_lib.h")) {
                return r;
            }
        }
        return "";
    }

    // libwebp and libwebpdemux from Homebrew, SGCL_LIBWEBP_ROOT to point
    // elsewhere
    inline std::string libwebp_root() {
        if (const char* r = std::getenv("SGCL_LIBWEBP_ROOT")) {
            return r;
        }
        for (const char* r : {"/opt/homebrew/opt/webp", "/usr/local/opt/webp"}) {
            if (std::filesystem::exists(std::string(r) + "/include/webp/demux.h")) {
                return r;
            }
        }
        return "";
    }

    // The oracle programs' time cap: the tests' one helper
    // (tests/common/capped_run.h; DESIGN 1591, 1596)
    using sgcl_test::capped_command;
    using sgcl_test::capped_options;
    using sgcl_test::capped_run;
    using sgcl_test::run_capped;

    // Every program a codec test starts runs under the cap (DESIGN 1604).
    // The caps by the kind of work, generous nets and never the assertion
    // (RULES section 7, "Under load"): a probe for a program on the path
    // (`command -v`, `go env`) 30 s; one query of an oracle (one file, one
    // symbol) 120 s; a reference tool that makes a file or reads a batch of
    // them (ffmpeg, exrmetrics, sips, cjpeg, Vision's --batch) 300 s; a
    // build of an oracle program (cc, go build) 600 s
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
    // 0 when it succeeded; its standard output and error are dropped
    inline int run_status(const std::string& cmd, unsigned seconds) {
        const capped_run r = run_capped(cmd, seconds);
        dropped(r, cmd, seconds);
        return r.status;
    }

    // Whether a program is on the path (the shell's `command -v`)
    inline bool have_program(const std::string& name) {
        return run_status("/bin/sh -c 'command -v " + name + "'", probe_cap) == 0;
    }

    // What a program printed on its standard output, nullopt when it ran
    // and failed or the cap ended it
    inline std::optional<std::string> output_of(const std::string& cmd, unsigned seconds) {
        capped_run r = run_capped(cmd, seconds);
        if (dropped(r, cmd, seconds) || r.status != 0) {
            return std::nullopt;
        }
        return std::move(r.out);
    }

    // The C oracle's path, "" when it cannot be built
    inline const std::string& c_oracle() {
        static std::string path = [] {
            const std::string png = libpng_root();
            if (png.empty() || !have_program("cc")) {
                return std::string();
            }
            auto src = repository_root() / "tools" / "codec_oracle.c";
            auto out = scratch_path("sgcl_codec_oracles") / "oracle_c";
            std::string base = "cc -O2 -o '" + out.string() + "' '" + src.string() + "' -I'" + png + "/include' -L'" + png + "/lib' -lpng";
            // with libjpeg and giflib when there are (their modes), else without
            const std::string jpeg = libjpeg_root(), gif = giflib_root();
            const std::string with_jpeg = jpeg.empty() ? " -DCODEC_ORACLE_NO_JPEG" : " -I'" + jpeg + "/include' -L'" + jpeg + "/lib' -ljpeg";
            const std::string with_gif = gif.empty() ? " -DCODEC_ORACLE_NO_GIF" : " -I'" + gif + "/include' -L'" + gif + "/lib' -lgif";
            const std::string webp = libwebp_root();
            const std::string with_webp = webp.empty() ? " -DCODEC_ORACLE_NO_WEBP" : " -I'" + webp + "/include' -L'" + webp + "/lib' -lwebp -lwebpdemux";
            if (run_status(base + with_jpeg + with_gif + with_webp, build_cap) == 0) {
                return out.string();
            }
            if (run_status(base + " -DCODEC_ORACLE_NO_JPEG -DCODEC_ORACLE_NO_GIF -DCODEC_ORACLE_NO_WEBP", build_cap) != 0) {
                return std::string();
            }
            return out.string();
        }();
        return path;
    }

    // The Go oracle's path, "" when it cannot be built
    inline const std::string& go_oracle() {
        static std::string path = [] {
            if (!have_program("go")) {
                return std::string();
            }
            auto src = repository_root() / "tools" / "codec_oracle.go";
            auto out = scratch_path("sgcl_codec_oracles") / "oracle_go";
            std::string cmd = "go build -o '" + out.string() + "' '" + src.string() + "'";
            if (run_status(cmd, build_cap) != 0) {
                return std::string();
            }
            return out.string();
        }();
        return path;
    }

    // The Go oracle of WebP (tools/codec_oracle_webp.go, golang.org/x/image/
    // webp): built in a module of its own from the module cache in
    // ~/Programming/oracles/gomod, offline; "" when it cannot be built
    inline const std::string& go_webp_oracle() {
        static std::string path = [] {
            const char* home = std::getenv("HOME");
            if (!home || !have_program("go")) {
                return std::string();
            }
            const std::string cache = std::string(home) + "/Programming/oracles/gomod";
            if (!std::filesystem::is_directory(cache + "/golang.org/x/image@v0.46.0/webp")) {
                return std::string();
            }
            auto dir = scratch_path("sgcl_codec_oracle_webp_go");
            std::filesystem::copy_file(repository_root() / "tools" / "codec_oracle_webp.go", dir / "main.go",
                                       std::filesystem::copy_options::overwrite_existing);
            {
                std::ofstream mod(dir / "go.mod");
                mod << "module sgcl_codec_oracle_webp\n\ngo 1.26\n\nrequire golang.org/x/image v0.46.0\n";
            }
            auto out = dir / "codec_oracle_webp";
            const std::string cmd = "env GOFLAGS=-mod=mod GOPROXY=off GOSUMDB=off GOMODCACHE='" + cache + "' go build -o '" + out.string() + "' .";
            const capped_run built = run_capped(cmd, build_cap, {.dir = dir});
            if (dropped(built, cmd, build_cap) || built.status != 0) {
                return std::string();
            }
            return out.string();
        }();
        return path;
    }

    // The HEIF oracle's path (ImageIO, macOS: tools/codec_oracle_heif.c),
    // "" elsewhere or when it cannot be built. Built for the tests' own
    // architecture: an x86-64 build under Rosetta runs x86-64 ImageIO, whose
    // HEVC and AV1 decoders give other pixels than arm64's
    inline const std::string& heif_oracle() {
        static std::string path = [] {
#if defined(__APPLE__)
            if (!have_program("cc")) {
                return std::string();
            }
#if defined(__x86_64__)
            const std::string arch = "x86_64";
#else
            const std::string arch = "arm64";
#endif
            auto src = repository_root() / "tools" / "codec_oracle_heif.c";
            auto out = scratch_path("sgcl_codec_oracles") / ("oracle_heif_" + arch);
            const std::string cmd = "cc -O2 -arch " + arch + " -o '" + out.string() + "' '" + src.string() +
                                    "' -framework ImageIO -framework CoreGraphics -framework CoreFoundation";
            if (run_status(cmd, build_cap) != 0) {
                return std::string();
            }
            return out.string();
#else
            return std::string();
#endif
        }();
        return path;
    }

    // The metadata oracle's path (ImageIO, macOS: tools/codec_oracle_metadata.c),
    // "" elsewhere or when it cannot be built
    inline const std::string& metadata_oracle() {
        static std::string path = [] {
#if defined(__APPLE__)
            if (!have_program("cc")) {
                return std::string();
            }
            auto src = repository_root() / "tools" / "codec_oracle_metadata.c";
            auto out = scratch_path("sgcl_codec_oracles") / "oracle_metadata";
            const std::string cmd = "cc -O2 -o '" + out.string() + "' '" + src.string() + "' -framework ImageIO -framework CoreFoundation";
            if (run_status(cmd, build_cap) != 0) {
                return std::string();
            }
            return out.string();
#else
            return std::string();
#endif
        }();
        return path;
    }

    // The float oracle's path (ImageIO, macOS: tools/codec_oracle_float.c:
    // HDR, EXR, PFM), "" elsewhere or when it cannot be built
    inline const std::string& float_oracle() {
        static std::string path = [] {
#if defined(__APPLE__)
            if (!have_program("cc")) {
                return std::string();
            }
            auto src = repository_root() / "tools" / "codec_oracle_float.c";
            auto out = scratch_path("sgcl_codec_oracles") / "oracle_float";
            const std::string cmd = "cc -O2 -o '" + out.string() + "' '" + src.string() +
                                    "' -framework ImageIO -framework CoreGraphics -framework CoreFoundation";
            if (run_status(cmd, build_cap) != 0) {
                return std::string();
            }
            return out.string();
#else
            return std::string();
#endif
        }();
        return path;
    }

    // The barcode oracle's path (Vision, macOS: tools/codec_oracle_barcode.m),
    // "" elsewhere or when it cannot be built
    inline const std::string& barcode_oracle() {
        static std::string path = [] {
#if defined(__APPLE__)
            if (!have_program("cc")) {
                return std::string();
            }
            auto src = repository_root() / "tools" / "codec_oracle_barcode.m";
            auto out = scratch_path("sgcl_codec_oracles") / "oracle_barcode";
            const std::string cmd = "cc -O2 -fobjc-arc -o '" + out.string() + "' '" + src.string() +
                                    "' -framework Foundation -framework Vision -framework ImageIO -framework CoreGraphics";
            if (run_status(cmd, build_cap) != 0) {
                return std::string();
            }
            return out.string();
#else
            return std::string();
#endif
        }();
        return path;
    }

    // An independent generator of symbols, libzint (BSD-3-Clause) through a
    // small program of its API: the path in SGCL_ZINT_ORACLE, "" when unset
    // or missing (the tests that need it skip). It prints "<rows> <width>"
    // and a line a row: its height, a space, its modules as 0 and 1
    inline std::string zint_oracle() {
        const char* p = std::getenv("SGCL_ZINT_ORACLE");
        return p && std::filesystem::exists(p) ? std::string(p) : std::string();
    }

    // The QR oracle's path (CoreImage, macOS: tools/codec_oracle_qr.m), "" elsewhere
    // or when it cannot be built
    inline const std::string& qr_oracle() {
        static std::string path = [] {
#if defined(__APPLE__)
            if (!have_program("cc")) {
                return std::string();
            }
            auto src = repository_root() / "tools" / "codec_oracle_qr.m";
            auto out = scratch_path("sgcl_codec_oracles") / "oracle_qr";
            const std::string cmd = "cc -O2 -fobjc-arc -o '" + out.string() + "' '" + src.string() +
                                    "' -framework Foundation -framework CoreImage -framework CoreGraphics";
            if (run_status(cmd, build_cap) != 0) {
                return std::string();
            }
            return out.string();
#else
            return std::string();
#endif
        }();
        return path;
    }

    // What a command printed, or nullopt when it failed or the cap ended
    // it (a dropped query, which fails the test)
    inline std::optional<std::string> run_text(const std::string& cmd, unsigned seconds = query_cap) {
        return output_of(cmd, seconds);
    }

    // What the metadata oracle read of a file, key by key; nullopt when it
    // refused the file
    inline std::optional<std::map<std::string, std::string>> run_metadata_oracle(const std::string& file) {
        const std::string& exe = metadata_oracle();
        if (exe.empty()) {
            return std::nullopt;
        }
        const std::optional<std::string> read = output_of("'" + exe + "' '" + file + "'", query_cap);
        if (!read) {
            return std::nullopt;
        }
        const std::string& out = *read;
        std::map<std::string, std::string> m;
        size_t at = 0;
        while (at < out.size()) {
            size_t nl = out.find('\n', at);
            if (nl == std::string::npos) {
                nl = out.size();
            }
            const std::string line = out.substr(at, nl - at);
            const size_t eq = line.find('=');
            if (eq != std::string::npos) {
                m[line.substr(0, eq)] = line.substr(eq + 1);
            }
            at = nl + 1;
        }
        return m;
    }

    // What an oracle made of a file: the header line and the pixels, or
    // nullopt when it refused the file
    struct oracle_image {
        uint32_t width = 0;
        uint32_t height = 0;
        int depth = 0;
        std::string pixels;
    };

    inline std::optional<oracle_image> run_oracle(const std::string& exe, const std::string& mode, const std::string& file) {
        const std::optional<std::string> read = output_of("'" + exe + "' " + mode + " '" + file + "'", query_cap);
        if (!read) {
            return std::nullopt;
        }
        const std::string& out = *read;
        oracle_image im;
        auto nl = out.find('\n');
        if (nl == std::string::npos || std::sscanf(out.c_str(), "%u %u %d", &im.width, &im.height, &im.depth) != 3) {
            return std::nullopt;
        }
        im.pixels = out.substr(nl + 1);
        return im;
    }

    // An image of the module in the oracles' form: RGBA at `depth` bits, a
    // 16-bit channel big-endian
    inline std::string oracle_form(const sgcl::codec::image& im, int depth) {
        using sgcl::codec::pixel_format;
        sgcl::codec::image rgba = im.convert(depth == 16 ? pixel_format::rgba16 : pixel_format::rgba8);
        auto px = rgba.pixels();
        std::string out(reinterpret_cast<const char*>(px.data()), px.size());
        if (depth == 16) {
            for (size_t i = 0; i + 1 < out.size(); i += 2) {
                uint16_t v;
                std::memcpy(&v, out.data() + i, 2);
                out[i] = char(v >> 8);
                out[i + 1] = char(v & 0xFF);
            }
        }
        return out;
    }
}
