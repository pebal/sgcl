//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of src/codec/detail/heif_apple.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/codec/detail/pixels.h>
#include <sgcl/codec/error.h>
#include <sgcl/codec/image.h>
#include <sgcl/codec/pixels.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/writer.h>
#include <src/codec/detail/apple_imageio.h>
#include <src/codec/detail/heif_apple.h>
#include <src/codec/detail/output.h>

#include <cstddef>
#include <cstdint>
#include <exception>
#include <utility>

namespace sgcl::inline v1::codec::detail {
#if (defined(__APPLE__))
    apple::Owned heif_cgimage(const image& im, apple::Owned& space, apple::Owned& provider) noexcept {

        using namespace apple;
        const pixel_format f = im.format();
        const bool gray = f == pixel_format::gray8 || f == pixel_format::gray16 || f == pixel_format::gray_alpha8 || f == pixel_format::gray_alpha16;
        const bool alpha = f == pixel_format::gray_alpha8 || f == pixel_format::gray_alpha16 || f == pixel_format::rgba8 || f == pixel_format::rgba16;
        const bool deep = f == pixel_format::gray16 || f == pixel_format::gray_alpha16 || f == pixel_format::rgb16 || f == pixel_format::rgba16;
        const auto icc = im.icc();
        if (!icc.empty()) {
            Owned data(data_create(nullptr, reinterpret_cast<const uint8_t*>(icc.data()), Index(icc.size())));
            Owned from_icc(data ? color_space_create_with_icc(data.get()) : nullptr);
            if (from_icc && color_space_model(from_icc.get()) == (gray ? ModelMonochrome : ModelRgb)) {
                space = std::move(from_icc);
            }
        }
        if (!space) {
            space = Owned(color_space_create_with_name(gray ? color_space_gray : color_space_srgb));
        }
        const auto px = im.pixels();
        provider = Owned(provider_create_with_data(nullptr, px.data(), px.size(), nullptr));
        const size_t bpc = deep ? 16 : 8;
        const size_t channels = bytes_per_pixel(f) / (deep ? 2 : 1);
        return Owned(image_create(im.width(), im.height(), bpc, bpc * channels, im.stride(), space.get(),
                                  (alpha ? AlphaLast : AlphaNone) | (deep ? ByteOrder16Little : 0), provider.get(), nullptr, false, 0));
    }

    size_t HeifConsumer::put(void* info, const void* buffer, size_t count) noexcept {
        auto* self = static_cast<HeifConsumer*>(info);
        if (self->failed) {
            return 0;
        }
        try {
            if (!self->sink.put(static_cast<const uint8_t*>(buffer), count)) {
                self->failed = true;
                return 0;
            }
        } catch (...) {
            self->thrown = std::current_exception();
            self->failed = true;
            return 0;
        }
        return count;
    }

    expected<vector<byte>, error> heif_encode(const image& im, int quality) noexcept {
        using namespace apple;
        Owned data(data_create_mutable(nullptr, 0));
        if (!data) [[unlikely]] {
            sgcl::detail::os::memory_refused("a CFData for the encoded file");
        }
        auto r = heif_encode_into(im, quality, [&](Ref type) {
            return Owned(destination_create_with_data(data.get(), type, 1, nullptr));
        });
        if (!r) {
            return unexpected(r.error());
        }
        const auto* p = reinterpret_cast<const byte*>(data_bytes(data.get()));
        const size_t n = size_t(data_length(data.get()));
        vector<byte> out;
        out.reserve(n);
        out.insert(out.end(), p, p + n);
        return out;
    }

    expected<void, error> heif_encode(const image& im, int quality, const io::writer& out) {
        using namespace apple;
        HeifConsumer to{WriterSink{out, 0, nullopt}, false, nullptr};
        const ConsumerCallbacks callbacks{&HeifConsumer::put, nullptr};
        Owned consumer(consumer_create(&to, &callbacks));
        if (!consumer) [[unlikely]] {
            sgcl::detail::os::memory_refused("a CGDataConsumer for the stream");
        }
        auto r = heif_encode_into(im, quality, [&](Ref type) {
            return Owned(destination_create_with_consumer(consumer.get(), type, 1, nullptr));
        });
        if (to.thrown) {
            std::rethrow_exception(to.thrown);
        }
        if (to.sink.failure) {
            return unexpected(*to.sink.failure);
        }
        return r;
    }
#endif
}
