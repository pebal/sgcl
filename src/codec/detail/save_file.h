//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The library's own (src/, never installed): a file written beside its
// place and renamed over it, and the tasks of sgcl/codec/files.h
#include <sgcl/async/coroutine.h>
#include <sgcl/codec/error.h>
#include <sgcl/codec/files.h>
#include <sgcl/async/blocking.h>
#include <sgcl/codec/image.h>
#include <sgcl/codec/options.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/io/detail/beneath.h>
#include <sgcl/io/error.h>
#include <sgcl/io/file.h>

#include <cstdint>
#include <string>

namespace sgcl::inline v1::codec {
    namespace detail {
        // by value: a task is lazy, the caller's arguments may be gone
        // before it runs
        inline async::task<expected<image, error>> load_task(string path, decode_options o) noexcept {
            co_return co_await async::spawn_blocking([path, o] { return load(path, o); });
        }

        enum class SaveFormat : uint8_t { png, jpeg, gif, webp, heif, bmp, tiff, ico, cur, qoi, pbm, pgm, ppm, pam, pnm, pfm, hdr, exr, unwritten, unknown };

        // The format the path's extension names, letters of either case:
        // .png, .jpg or .jpeg, .gif, .webp, .heic or .heif, .bmp, .tif or
        // .tiff, .ico, .cur, .qoi, .pbm, .pgm, .ppm, .pam, .pnm, .pfm, .hdr
        // or .pic, .exr; .avif and .jxl
        // are formats the module reads and does not write; anything else,
        // including no extension, is unknown
        SGCL_API SaveFormat save_format(string_view path, std::string& extension) noexcept;

        // The file written as a temporary beside path (io's TempBeside: a
        // name of its own made with O_EXCL in path's directory, so never a
        // file, a symbolic link or a FIFO somebody put there, and never one
        // another save of the same path writes: audit codec-enc 1), renamed
        // over path by done(); removed otherwise: a failure, of the stream
        // or of the encoder (an exception too), leaves neither a temporary
        // nor a half file, and path as it was
        class PartFile {
        public:
            // the path copied once: the file and its errors keep it (DESIGN 985: a string of a view spelled)
            SGCL_INLINE_HOT explicit PartFile(string_view path)
            : _path(string(path)) {
            }

            PartFile(const PartFile&) = delete;
            PartFile& operator=(const PartFile&) = delete;

            SGCL_INLINE_HOT ~PartFile() {
                if (_file) {
                    (void)_file->close();
                }
                // _temp's destructor removes the temporary unless done() renamed it
            }

            SGCL_INLINE_HOT expected<void, error> create() noexcept {
                const int fd = _temp.open(_path.as_string_view());
                if (fd < 0) {
                    return unexpected(error(io::last_error("create", _path), 0));
                }
                _file.emplace(io::from_fd(fd, _path));
                return {};
            }

            SGCL_INLINE_HOT io::file& file() noexcept {
                return *_file;
            }

            // closed, then renamed over the path
            SGCL_API expected<void, error> done() noexcept;

        private:
            string _path;
            io::detail::TempBeside _temp;
            optional<io::file> _file;
        };

        SGCL_API expected<void, error> save(const image& im, string_view path, const save_options& o);

        inline async::task<expected<void, error>> save_task(image im, string path, save_options o) noexcept {

            co_return co_await async::spawn_blocking([im, path, o] { return detail::save(im, path, o); });
        }
    }
}
