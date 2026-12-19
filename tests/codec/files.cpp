//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Images on files: codec::load, image::save and codec::save, and their
// tasks. A file saved holds what the format's encode writes (PNG and JPEG
// byte for byte) and loads back; the extension names the format in either
// case; .avif and any other extension are errc::unsupported
// with nothing written; a failure (a stream's, an encoder's exception)
// leaves no temporary and the path as it was; a file that does not open is
// errc::io with io's error inside. The temporary is a name of its own made
// with O_EXCL beside the path: a link or a FIFO somebody put at the old
// path + ".part" is never opened (audit codec-enc 1).
#include <tests/codec/common.h>
#include <tests/common/temp_dir.h>
#include <sgcl/io/file.h>

#include <atomic>
#include <chrono>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>

namespace {
    using namespace sgcl;
    using codec::pixel_format;

    struct Scratch {
        std::string dir;

        Scratch() {
            static std::atomic<int> n{0};
            dir = (sgcl_test::temp_root() / ("sgcl_codec_files_" + std::to_string(::getpid()) + "_" + std::to_string(n++))).string();
            std::filesystem::create_directories(dir);
        }

        ~Scratch() {
            std::filesystem::remove_all(dir);
        }

        string operator/(const std::string& name) const {
            return string(dir + "/" + name);
        }
    };

    std::string bytes_of(const string& path) {
        std::ifstream in(std::string(path.as_string_view()), std::ios::binary);
        std::stringstream ss;
        ss << in.rdbuf();
        return ss.str();
    }

    bool exists(const string& path) {
        return std::filesystem::exists(std::string(path.as_string_view()));
    }

    // A picture with gradients and edges, of the format asked for
    codec::image picture(pixel_format f, uint32_t w = 37, uint32_t h = 23) {
        codec::image rgba(w, h, pixel_format::rgba8);
        auto* p = reinterpret_cast<uint8_t*>(rgba.pixels().data());
        for (uint32_t y = 0; y < h; ++y) {
            for (uint32_t x = 0; x < w; ++x) {
                uint8_t* q = p + (size_t(y) * w + x) * 4;
                q[0] = uint8_t(x * 7 + y);
                q[1] = uint8_t(y * 11);
                q[2] = uint8_t((x ^ y) * 5);
                q[3] = uint8_t(255 - x);
            }
        }
        return rgba.convert(f);
    }

    std::string pixels_of(const codec::image& im) {
        auto px = im.pixels();
        return std::string(reinterpret_cast<const char*>(px.data()), px.size());
    }

    std::string encoded(const vector<byte>& v) {
        return std::string(reinterpret_cast<const char*>(v.data()), v.size());
    }
}

TEST(CodecFiles_Tests, PngRoundTrip) {
    Scratch s;
    for (auto f : {pixel_format::rgb8, pixel_format::rgba8, pixel_format::gray8, pixel_format::rgba16}) {
        const codec::image im = picture(f);
        ASSERT_TRUE(im.save(s / "a.png"));
        // what png::encode writes, byte for byte
        EXPECT_EQ(bytes_of(s / "a.png"), encoded(codec::png::encode(im)));
        EXPECT_FALSE(exists(s / "a.png.part"));
        codec::image back = codec::load(s / "a.png");
        EXPECT_EQ(back.format(), f);
        EXPECT_EQ(pixels_of(back), pixels_of(im));
    }
    // the options' level reaches the encoder
    const codec::image im = picture(pixel_format::rgb8, 200, 100);
    ASSERT_TRUE(codec::save(im, s / "stored.png", {.level = 0}));
    EXPECT_EQ(bytes_of(s / "stored.png"), encoded(codec::png::encode(im, {.level = 0})));
}

TEST(CodecFiles_Tests, JpegRoundTrip) {
    Scratch s;
    const codec::image im = picture(pixel_format::rgb8);
    ASSERT_TRUE(im.save(s / "a.jpg"));
    EXPECT_EQ(bytes_of(s / "a.jpg"), encoded(codec::jpeg::encode(im)));
    ASSERT_TRUE(im.save(s / "b.JPEG", {.quality = 95, .subsampling = codec::jpeg::subsampling::s444}));
    EXPECT_EQ(bytes_of(s / "b.JPEG"), encoded(codec::jpeg::encode(im, {.quality = 95, .subsampling = codec::jpeg::subsampling::s444})));
    for (const char* name : {"a.jpg", "b.JPEG"}) {
        auto back = codec::load(s / name);
        ASSERT_TRUE(back) << name;
        EXPECT_EQ(back->width(), im.width());
        EXPECT_EQ(back->height(), im.height());
        EXPECT_EQ(back->format(), pixel_format::rgb8);
        // what the file decodes to: decode's pixels from the same bytes
        vector<byte> file = io::read_file(s / name);
        codec::image direct = codec::decode(file);
        EXPECT_EQ(pixels_of(*back), pixels_of(direct));
    }
}

TEST(CodecFiles_Tests, HeicRoundTrip) {
#if defined(__APPLE__)
    Scratch s;
    const codec::image im = picture(pixel_format::rgb8, 64, 48);
    auto saved = im.save(s / "a.heic");
    if (!saved && saved.error().code() == codec::errc::unsupported) {
        GTEST_SKIP() << "the system writes no HEIC here: " << saved.error().message().as_string_view();
    }
    ASSERT_TRUE(saved) << saved.error().message().as_string_view();
    EXPECT_FALSE(exists(s / "a.heic.part"));
    auto back = codec::load(s / "a.heic");
    ASSERT_TRUE(back) << back.error().message().as_string_view();
    EXPECT_EQ(back->width(), im.width());
    EXPECT_EQ(back->height(), im.height());
#else
    Scratch s;
    auto saved = picture(pixel_format::rgb8).save(s / "a.heic");
    ASSERT_FALSE(saved);
    EXPECT_EQ(saved.error().code(), codec::errc::unsupported);
    EXPECT_FALSE(exists(s / "a.heic"));
    EXPECT_FALSE(exists(s / "a.heic.part"));
#endif
}

TEST(CodecFiles_Tests, ExtensionsNotWritten) {
    Scratch s;
    const codec::image im = picture(pixel_format::rgba8);
    for (const char* name : {"a.avif", "a.xcf", "a.jxl", "noextension", "dir.png/x"}) {
        auto r = im.save(s / name);
        ASSERT_FALSE(r) << name;
        EXPECT_EQ(r.error().code(), codec::errc::unsupported) << name;
        EXPECT_FALSE(exists(s / name)) << name;
        EXPECT_FALSE(exists(string::concat(s / name, ".part"))) << name;
    }
    // a path with no extension: the message lists every extension written
    EXPECT_EQ(im.save(s / "noextension").error().message(), "offset 0: codec: a path with no extension (.png, .jpg, .jpeg, .gif, .webp, .heic, .heif, .bmp, .tiff, .ico, .qoi, .pnm...)");
}

// The extension is the program's path's: it goes into the message through
// escape_controls (RULES 4 "Errors", DESIGN 1050): what a terminal or a log
// would act on and the bytes that are not UTF-8 as \xHH, valid text kept
TEST(CodecFiles_Tests, AnExtensionInTheMessageIsEscaped) {
    Scratch s;
    const codec::image im = picture(pixel_format::rgb8);
    struct Case {
        std::string name, shown;
    };
    const Case cases[] = {
        {"a.p\x1B[2Jng", ".p\\x1B[2jng is no format"},               // ESC: a terminal's sequence (the extension lowered)
        {"a.x\x0Ay", ".x\\x0Ay is no format"},                       // LF: a forged line of a log
        {"a.p\xFFng", ".p\\xFFng is no format"},                     // a byte that is not UTF-8
        {"a.\xE2\x80\xAEgnp", ".\\xE2\\x80\\xAEgnp is no format"},  // U+202E, which shows "png" backwards
        {"a.\xC5\xBC\xC3\xB3\xC5\x82w", ".\xC5\xBC\xC3\xB3\xC5\x82w is no format"},   // valid UTF-8 ("zolw" with its marks) kept
        {"a.avif\x07", ".avif\\x07 is no format"},
    };
    for (const Case& c : cases) {
        auto r = im.save(s / c.name);
        ASSERT_FALSE(r);
        EXPECT_EQ(r.error().code(), codec::errc::unsupported);
        const std::string m(r.error().message().as_string_view());
        EXPECT_NE(m.find("codec: " + c.shown), std::string::npos) << m;
        EXPECT_EQ(m.find('\x1B'), std::string::npos);
        EXPECT_EQ(m.find('\n'), std::string::npos);
    }
    // an extension read but not written (avif, jxl: their names alone) as before
    EXPECT_EQ(im.save(s / "a.JXL").error().message(), "offset 0: codec: .jxl is read, not written (no encoder)");
}

TEST(CodecFiles_Tests, FailureLeavesNoPart) {
    Scratch s;
    const codec::image im = picture(pixel_format::rgb8);
    // the encoder's contract broken (a quality outside 1..100): its
    // exception passes, and neither the part nor the file stays
    EXPECT_THROW((void)im.save(s / "q.jpg", {.quality = 0}), std::invalid_argument);
    EXPECT_FALSE(exists(s / "q.jpg"));
    EXPECT_FALSE(exists(s / "q.jpg.part"));
    // the rename fails (path is a directory with a file in it): errc::io,
    // the part removed, the directory as it was
    std::filesystem::create_directories(std::string((s / "taken.png").as_string_view()));
    std::ofstream(std::string((s / "taken.png/inside").as_string_view())) << "x";
    auto r = im.save(s / "taken.png");
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), codec::errc::io);
    ASSERT_TRUE(r.error().io_error().has_value());
    EXPECT_FALSE(exists(s / "taken.png.part"));
    EXPECT_TRUE(std::filesystem::is_directory(std::string((s / "taken.png").as_string_view())));
    EXPECT_EQ(bytes_of(s / "taken.png/inside"), "x");
    // the part cannot be made (no such directory): errc::io, nothing written
    auto m = im.save(s / "missing/a.png");
    ASSERT_FALSE(m);
    EXPECT_EQ(m.error().code(), codec::errc::io);
    EXPECT_FALSE(exists(s / "missing"));
    // an existing file is replaced whole
    ASSERT_TRUE(im.save(s / "over.png"));
    ASSERT_TRUE(picture(pixel_format::gray8).save(s / "over.png"));
    EXPECT_EQ(codec::load(s / "over.png")->format(), pixel_format::gray8);
}

TEST(CodecFiles_Tests, LoadErrors) {
    Scratch s;
    auto missing = codec::load(s / "none.png");
    ASSERT_FALSE(missing);
    EXPECT_EQ(missing.error().code(), codec::errc::io);
    ASSERT_TRUE(missing.error().io_error().has_value());
    EXPECT_TRUE(missing.error().io_error()->is_not_found());
    // a file of no image format: decode's error
    std::ofstream(std::string((s / "text.png").as_string_view())) << "not an image at all";
    auto text = codec::load(s / "text.png");
    ASSERT_FALSE(text);
    EXPECT_EQ(text.error().code(), codec::errc::unsupported);
    // the format by the signature, not the name
    ASSERT_TRUE(picture(pixel_format::rgb8).save(s / "real.png"));
    std::filesystem::rename(std::string((s / "real.png").as_string_view()), std::string((s / "named.jpg").as_string_view()));
    auto sniffed = codec::load(s / "named.jpg");
    ASSERT_TRUE(sniffed);
    EXPECT_EQ(pixels_of(*sniffed), pixels_of(picture(pixel_format::rgb8)));
    // the options pass to decode
    auto rgba = codec::load(s / "named.jpg", {.want = pixel_format::rgba8});
    ASSERT_TRUE(rgba);
    EXPECT_EQ(rgba->format(), pixel_format::rgba8);
}

TEST(CodecFiles_Tests, AnImageTheFormatCannotHold) {
    // a JPEG side past 65 535: errc::invalid_argument, no part and no file
    Scratch s;
    const codec::image wide(65536, 1, pixel_format::gray8);
    auto r = wide.save(s / "wide.jpg");
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), codec::errc::invalid_argument);
    EXPECT_FALSE(exists(s / "wide.jpg"));
    EXPECT_FALSE(exists(string::concat(s / "wide.jpg", ".part")));
    EXPECT_TRUE(wide.save(s / "wide.png"));
}

TEST(CodecFiles_Tests, AMovedFromImageEncodesAsItsSource) {
    // a moved-from image is another handle of the same image (a move
    // copies the word): every function taking an image writes what it
    // writes for the image moved into (DESIGN 408)
    Scratch s;
    codec::image moved = picture(pixel_format::rgb8);
    const codec::image target = std::move(moved);
    EXPECT_EQ(encoded(*codec::png::encode(moved)), encoded(*codec::png::encode(target)));
    EXPECT_EQ(encoded(*codec::png::encode(moved, {.level = compress::level(1)})), encoded(*codec::png::encode(target, {.level = compress::level(1)})));
    EXPECT_EQ(encoded(*codec::jpeg::encode(moved)), encoded(*codec::jpeg::encode(target)));
    EXPECT_EQ(encoded(*codec::jpeg::encode(moved, {.quality = 90})), encoded(*codec::jpeg::encode(target, {.quality = 90})));
    io::buffer png_out, jpeg_out;
    ASSERT_TRUE(codec::png::encode(moved, png_out));
    ASSERT_TRUE(codec::jpeg::encode(moved, jpeg_out));
    auto png_held = png_out.data();
    auto jpeg_held = jpeg_out.data();
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(png_held.data()), png_held.size()), encoded(*codec::png::encode(target)));
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(jpeg_held.data()), jpeg_held.size()), encoded(*codec::jpeg::encode(target)));
    // HEIC (where the system writes it): the file decodes to the image's size
    auto heic = codec::heif::encode(moved);
    EXPECT_EQ(bool(heic), bool(codec::heif::encode(target)));
    if (heic) {
        auto back = codec::heif::decode(*heic);
        ASSERT_TRUE(back);
        EXPECT_EQ(back->width(), target.width());
        EXPECT_EQ(back->height(), target.height());
        io::buffer heif_out;
        EXPECT_TRUE(codec::heif::encode(moved, heif_out, {.quality = 50}));
    }
    // the files: as the target's, byte for byte
    ASSERT_TRUE(moved.save(s / "m.png"));
    ASSERT_TRUE(codec::save(moved, s / "f.jpg", {.quality = 90}));
    ASSERT_TRUE(target.save(s / "t.png"));
    ASSERT_TRUE(target.save(s / "t.jpg", {.quality = 90}));
    EXPECT_EQ(bytes_of(s / "m.png"), bytes_of(s / "t.png"));
    EXPECT_EQ(bytes_of(s / "f.jpg"), bytes_of(s / "t.jpg"));
    EXPECT_TRUE(moved.async_save(s / "a.png").wait());
    EXPECT_TRUE(codec::async_save(moved, s / "b.png").wait());
    EXPECT_EQ(bytes_of(s / "a.png"), bytes_of(s / "t.png"));
    EXPECT_EQ(bytes_of(s / "b.png"), bytes_of(s / "t.png"));
}

TEST(CodecFiles_Tests, DefaultOptionsDoNotThrow) {
    // the forms declared noexcept are noexcept with their default options:
    // PNG's default level is a constant, not compress::level(int)
    const codec::image im(1, 1, pixel_format::gray8);
    const string path("a.png");
    static_assert(std::is_nothrow_default_constructible_v<codec::png::options>);
    static_assert(std::is_nothrow_default_constructible_v<codec::save_options>);
    static_assert(noexcept(codec::png::encode(im)));
    static_assert(noexcept(codec::async_save(im, path)));
    static_assert(noexcept(im.async_save(path)));
    EXPECT_EQ(codec::png::options{}.level, compress::level(7));
    EXPECT_EQ(codec::save_options{}.level, compress::level(7));
}

TEST(CodecFiles_Tests, Tasks) {
    Scratch s;
    auto t = [](string dir) -> async::task<bool> {
        const codec::image im = picture(pixel_format::rgb8);
        bool ok = bool(co_await im.async_save(dir + "/a.png"));
        ok = ok && bool(co_await codec::async_save(im, dir + "/b.jpg", {.quality = 90}));
        ok = ok && bool(co_await im.async_save(dir + "/c.jpg", {.quality = 90}));
        auto a = co_await codec::async_load(dir + "/a.png");
        ok = ok && a && pixels_of(*a) == pixels_of(im);
        auto b = co_await codec::async_load(dir + "/b.jpg", {.want = pixel_format::rgba8});
        ok = ok && b && b->format() == pixel_format::rgba8;
        auto bad = co_await im.async_save(dir + "/d.avif");
        ok = ok && !bad && bad.error().code() == codec::errc::unsupported;
        co_return ok;
    }(string(s.dir));
    EXPECT_TRUE(t.wait());
    EXPECT_EQ(bytes_of(s / "b.jpg"), bytes_of(s / "c.jpg"));
}

// The names in the scratch directory that hold ".tmp-": temporaries left
static int temporaries_in(const std::string& dir) {
    int n = 0;
    for (const auto& e : std::filesystem::directory_iterator(dir)) {
        n += e.path().filename().string().find(".tmp-") != std::string::npos;
    }
    return n;
}

// The audit's case (codec-enc 1): path + ".part" was opened with
// O_CREAT|O_TRUNC, so a link planted under that name had its target
// truncated and written with the image. Fails before: the sentinel holds
// the PNG
TEST(CodecFiles_Tests, ALinkPlantedAtThePartsName) {
    Scratch s;
    const codec::image im = picture(pixel_format::rgb8);
    std::ofstream(std::string((s / "sentinel").as_string_view())) << "sentinel";
    ASSERT_EQ(::symlink(std::string((s / "sentinel").as_string_view()).c_str(), std::string((s / "x.png.part").as_string_view()).c_str()), 0);
    ASSERT_TRUE(im.save(s / "x.png"));
    EXPECT_EQ(bytes_of(s / "sentinel"), "sentinel");
    EXPECT_EQ(bytes_of(s / "x.png"), encoded(codec::png::encode(im)));
    EXPECT_TRUE(std::filesystem::is_symlink(std::string((s / "x.png.part").as_string_view())));   // not ours: left as it was
    // a link at the path itself: replaced by the rename, its target untouched
    ASSERT_EQ(::symlink(std::string((s / "sentinel").as_string_view()).c_str(), std::string((s / "y.png").as_string_view()).c_str()), 0);
    ASSERT_TRUE(im.save(s / "y.png"));
    EXPECT_EQ(bytes_of(s / "sentinel"), "sentinel");
    EXPECT_FALSE(std::filesystem::is_symlink(std::string((s / "y.png").as_string_view())));
    EXPECT_EQ(temporaries_in(s.dir), 0);
}

// The audit's case: a FIFO at path + ".part" made the save's open wait for
// a reader for ever. A helper opens the FIFO for reading after 3 s, should
// the save still wait then, so that the test ends either way. Fails before:
// the save takes the 3 s (and then fails)
TEST(CodecFiles_Tests, AFifoPlantedAtThePartsName) {
    Scratch s;
    const codec::image im = picture(pixel_format::rgb8);
    const std::string fifo = std::string((s / "z.png.part").as_string_view());
    ASSERT_EQ(::mkfifo(fifo.c_str(), 0600), 0);
    std::atomic<bool> done{false};
    std::atomic<bool> unblocked{false};   // the helper had to open the FIFO: the save waited for a reader
    std::thread unblock([fifo, &done, &unblocked] {   // plain strings and atomics: no handle in the thread's closure
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        while (!done.load() && std::chrono::steady_clock::now() < until) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        if (!done.load()) {
            unblocked = true;
            const int fd = ::open(fifo.c_str(), O_RDONLY | O_NONBLOCK);
            if (fd >= 0) {
                ::close(fd);
            }
        }
    });
    const bool saved = bool(im.save(s / "z.png"));
    done.store(true);
    unblock.join();
    EXPECT_TRUE(saved);
    // no wait for a reader, seen directly, not against the clock
    // (RULES, tests under load; the bound was 2 s, the helper's 3 s)
    EXPECT_FALSE(unblocked.load());
    EXPECT_EQ(bytes_of(s / "z.png"), encoded(codec::png::encode(im)));
    struct ::stat st;
    ASSERT_EQ(::lstat(fifo.c_str(), &st), 0);
    EXPECT_TRUE(S_ISFIFO(st.st_mode));   // not ours: left as it was
    EXPECT_EQ(temporaries_in(s.dir), 0);
}

// Two saves of one path at once (an autosave beside a save) shared one
// .part: each truncated and wrote it, and the file renamed could hold the
// bytes of both. Each has a temporary of its own now: the path ends as
// one of the two images whole
TEST(CodecFiles_Tests, TwoSavesOfOnePathAtOnce) {
    Scratch s;
    const codec::image a = picture(pixel_format::rgb8, 300, 200);
    const codec::image b = picture(pixel_format::gray8, 301, 199);
    const std::string as_a = encoded(codec::png::encode(a));
    const std::string as_b = encoded(codec::png::encode(b));
    for (int round = 0; round < 20; ++round) {
        auto first = async::spawn(a.async_save(s / "both.png"));
        auto second = async::spawn(b.async_save(s / "both.png"));
        EXPECT_TRUE(first.wait()) << round;
        EXPECT_TRUE(second.wait()) << round;
        const std::string now = bytes_of(s / "both.png");
        EXPECT_TRUE(now == as_a || now == as_b) << round;
    }
    EXPECT_EQ(temporaries_in(s.dir), 0);
}
