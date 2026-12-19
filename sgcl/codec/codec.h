//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

// The codec module: images in memory (image, pixel_format) and the file
// formats PNG, JPEG, GIF, WebP, BMP, TIFF, ICO, QOI, Netpbm, Radiance
// HDR and OpenEXR, and HEIF and AVIF through the system (heif.h); load and save on
// files (files.h); the families of its classes (family.h)
// IWYU pragma: begin_exports (the module's umbrella: every header it includes is its API)
#include <sgcl/codec/barcode.h>
#include <sgcl/codec/bmp.h>
#include <sgcl/codec/decode.h>
#include <sgcl/codec/error.h>
#include <sgcl/codec/exr.h>
#include <sgcl/codec/family.h>
#include <sgcl/codec/files.h>
#include <sgcl/codec/format.h>
#include <sgcl/codec/frames.h>
#include <sgcl/codec/gif.h>
#include <sgcl/codec/hdr.h>
#include <sgcl/codec/heif.h>
#include <sgcl/codec/ico.h>
#include <sgcl/codec/image.h>
#include <sgcl/codec/jpeg.h>
#include <sgcl/codec/jxl.h>
#include <sgcl/codec/metadata.h>
#include <sgcl/codec/options.h>
#include <sgcl/codec/png.h>
#include <sgcl/codec/qr.h>
#include <sgcl/codec/pnm.h>
#include <sgcl/codec/qoi.h>
#include <sgcl/codec/structured_append.h>
#include <sgcl/codec/tiff.h>
#include <sgcl/codec/webp.h>
// IWYU pragma: end_exports
