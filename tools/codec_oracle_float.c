/*------------------------------------------------------------------------------
 * SGCL: a C++20 application platform
 * Copyright (c) 2022-2026 Sebastian Nibisz
 * SPDX-License-Identifier: Apache-2.0
 *------------------------------------------------------------------------------
 * The oracle of the codec tests for the float formats (macOS): ImageIO's
 * reading and writing of Radiance HDR, OpenEXR and PFM, against which the
 * module's own decoders and encoders are held.
 *
 *   codec_oracle_float float <file>   the first image drawn into RGBA of
 *                                     floats in the extended linear sRGB
 *                                     space (values past 1 kept, alpha
 *                                     premultiplied as a bitmap context
 *                                     holds it): "W H", a line feed, then
 *                                     the pixels as little-endian floats
 *   codec_oracle_float meta <file>    "bits B", "float F", "alpha A",
 *                                     "type T" of the first image
 *   codec_oracle_float make <in> <out> <type>
 *                                     the first image of <in> written by
 *                                     ImageIO as <type> (com.ilm.openexr-image,
 *                                     public.radiance...); exit 1 when the
 *                                     system has no encoder of that type
 *   codec_oracle_float thumb <in> <out> <type>
 *                                     the same with a thumbnail embedded (a
 *                                     HEIC's thumbnail item, of the size
 *                                     ImageIO chooses); "W H" of the thumbnail
 *                                     ImageIO then reads from <out>
 *
 * Built by the tests (tests/codec/oracle.h):
 *   cc -O2 tools/codec_oracle_float.c -framework ImageIO -framework CoreGraphics -framework CoreFoundation
 * A file ImageIO refuses: "ERROR" on stderr, exit 1.
 */
#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <ImageIO/ImageIO.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static CGImageSourceRef open_source(const char* path) {
    CFURLRef url = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8*)path, (CFIndex)strlen(path), false);
    CGImageSourceRef src = url ? CGImageSourceCreateWithURL(url, NULL) : NULL;
    if (url) {
        CFRelease(url);
    }
    if (!src || CGImageSourceGetStatus(src) != kCGImageStatusComplete || CGImageSourceGetCount(src) == 0) {
        fprintf(stderr, "ERROR ImageIO refuses the file\n");
        exit(1);
    }
    return src;
}

static int has_alpha(CGImageRef img) {
    CGImageAlphaInfo a = CGImageGetAlphaInfo(img);
    return a != kCGImageAlphaNone && a != kCGImageAlphaNoneSkipFirst && a != kCGImageAlphaNoneSkipLast;
}

static int decode(const char* path) {
    CGImageSourceRef src = open_source(path);
    CGImageRef img = CGImageSourceCreateImageAtIndex(src, 0, NULL);
    if (!img) {
        fprintf(stderr, "ERROR no image\n");
        return 1;
    }
    const size_t w = CGImageGetWidth(img), h = CGImageGetHeight(img);
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceExtendedLinearSRGB);
    const size_t stride = w * 16;
    float* px = calloc(stride, h);
    CGBitmapInfo info = (has_alpha(img) ? kCGImageAlphaPremultipliedLast : kCGImageAlphaNoneSkipLast) | kCGBitmapFloatComponents | kCGBitmapByteOrder32Little;
    CGContextRef ctx = CGBitmapContextCreate(px, w, h, 32, stride, space, info);
    if (!ctx) {
        fprintf(stderr, "ERROR no bitmap context\n");
        return 1;
    }
    CGContextSetBlendMode(ctx, kCGBlendModeCopy);
    CGContextDrawImage(ctx, CGRectMake(0, 0, (CGFloat)w, (CGFloat)h), img);
    printf("%zu %zu\n", w, h);
    if (!has_alpha(img)) {
        for (size_t i = 0; i < w * h; ++i) {
            px[4 * i + 3] = 1.0f;
        }
    }
    fwrite(px, 4, w * h * 4, stdout);
    CGContextRelease(ctx);
    free(px);
    CGColorSpaceRelease(space);
    CGImageRelease(img);
    CFRelease(src);
    return 0;
}

static int meta(const char* path) {
    CGImageSourceRef src = open_source(path);
    CGImageRef img = CGImageSourceCreateImageAtIndex(src, 0, NULL);
    if (!img) {
        fprintf(stderr, "ERROR no image\n");
        return 1;
    }
    char type[128] = "";
    CFStringGetCString(CGImageSourceGetType(src), type, sizeof type, kCFStringEncodingUTF8);
    printf("bits %zu\nfloat %d\nalpha %d\ntype %s\n", CGImageGetBitsPerComponent(img), (CGImageGetBitmapInfo(img) & kCGBitmapFloatComponents) != 0,
           has_alpha(img), type);
    CGImageRelease(img);
    CFRelease(src);
    return 0;
}

static int make_with(const char* in, const char* out, const char* type_name, int thumb);

static int make(const char* in, const char* out, const char* type_name) {
    return make_with(in, out, type_name, 0);
}

static int make_with(const char* in, const char* out, const char* type_name, int thumb) {
    CGImageSourceRef src = open_source(in);
    CGImageRef img = CGImageSourceCreateImageAtIndex(src, 0, NULL);
    CFURLRef url = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8*)out, (CFIndex)strlen(out), false);
    CFStringRef type = CFStringCreateWithCString(NULL, type_name, kCFStringEncodingUTF8);
    CGImageDestinationRef dst = CGImageDestinationCreateWithURL(url, type, 1, NULL);
    if (!img || !dst) {
        fprintf(stderr, "ERROR no encoder of %s\n", type_name);
        return 1;
    }
    CFDictionaryRef props = NULL;
    if (thumb) {
        const void* keys[] = {kCGImageDestinationEmbedThumbnail};
        const void* values[] = {kCFBooleanTrue};
        props = CFDictionaryCreate(NULL, keys, values, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    }
    CGImageDestinationAddImage(dst, img, props);
    const int ok = CGImageDestinationFinalize(dst);
    if (props) {
        CFRelease(props);
    }
    CFRelease(dst);
    CFRelease(type);
    CFRelease(url);
    CGImageRelease(img);
    CFRelease(src);
    if (!ok) {
        fprintf(stderr, "ERROR the encoder failed\n");
        return 1;
    }
    return 0;
}

int main(int argc, char** argv) {
    if (argc == 3 && strcmp(argv[1], "float") == 0) {
        return decode(argv[2]);
    }
    if (argc == 3 && strcmp(argv[1], "meta") == 0) {
        return meta(argv[2]);
    }
    if (argc == 5 && strcmp(argv[1], "make") == 0) {
        return make(argv[2], argv[3], argv[4]);
    }
    if (argc == 5 && strcmp(argv[1], "thumb") == 0) {
        if (make_with(argv[2], argv[3], argv[4], 1) != 0) {
            return 1;
        }
        CGImageSourceRef src = open_source(argv[3]);
        const void* keys[] = {kCGImageSourceCreateThumbnailFromImageIfAbsent, kCGImageSourceCreateThumbnailFromImageAlways};
        const void* values[] = {kCFBooleanFalse, kCFBooleanFalse};
        CFDictionaryRef o = CFDictionaryCreate(NULL, keys, values, 2, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
        CGImageRef t = CGImageSourceCreateThumbnailAtIndex(src, 0, o);
        if (!t) {
            fprintf(stderr, "ERROR no thumbnail\n");
            return 1;
        }
        printf("%zu %zu\n", CGImageGetWidth(t), CGImageGetHeight(t));
        CGImageRelease(t);
        CFRelease(o);
        CFRelease(src);
        return 0;
    }
    fprintf(stderr, "usage: codec_oracle_float float|meta <file> | make <in> <out> <type> | thumb <in> <out> <type>\n");
    return 2;
}
