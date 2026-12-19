/*------------------------------------------------------------------------------
 * SGCL: a C++20 application platform
 * Copyright (c) 2022-2026 Sebastian Nibisz
 * SPDX-License-Identifier: Apache-2.0
 *------------------------------------------------------------------------------
 * The PDF417 symbols macOS draws (Core Image's CIPDF417BarcodeGenerator), for
 * tools/gen_pdf417_patterns.py: a symbol of the bytes given, byte compaction,
 * the level and the columns asked, printed as its width and height and then a
 * line of 0 and 1 a row of pixels (1 dark; a module a pixel).
 *
 *   pdf417_coreimage <hex bytes> <level 0..8> <columns 1..30>
 *
 *   cc -O1 -fobjc-arc tools/pdf417_coreimage.m -framework Foundation -framework CoreImage -framework CoreGraphics
 */
#import <CoreGraphics/CoreGraphics.h>
#import <CoreImage/CoreImage.h>
#import <Foundation/Foundation.h>

int main(int argc, char** argv) {
    @autoreleasepool {
        if (argc != 4) {
            fprintf(stderr, "usage: pdf417_coreimage <hex bytes> <level> <columns>\n");
            return 2;
        }
        NSMutableData* data = [NSMutableData data];
        for (const char* p = argv[1]; p[0] && p[1]; p += 2) {
            char pair[3] = {p[0], p[1], 0};
            uint8_t b = (uint8_t)strtoul(pair, NULL, 16);
            [data appendBytes:&b length:1];
        }
        CIFilter* f = [CIFilter filterWithName:@"CIPDF417BarcodeGenerator"];
        [f setValue:data forKey:@"inputMessage"];
        [f setValue:@3 forKey:@"inputCompactionMode"];   // bytes
        [f setValue:@(atoi(argv[2])) forKey:@"inputCorrectionLevel"];
        [f setValue:@(atoi(argv[3])) forKey:@"inputDataColumns"];
        CIImage* image = f.outputImage;
        if (!image) {
            fprintf(stderr, "no symbol\n");
            return 1;
        }
        const CGRect r = image.extent;
        const size_t w = (size_t)r.size.width, h = (size_t)r.size.height;
        uint8_t* px = calloc(w * h * 4, 1);
        CGColorSpaceRef space = CGColorSpaceCreateDeviceRGB();
        [[CIContext contextWithOptions:nil] render:image toBitmap:px rowBytes:w * 4 bounds:r format:kCIFormatRGBA8 colorSpace:space];
        CGColorSpaceRelease(space);
        printf("%zu %zu\n", w, h);
        for (size_t y = 0; y < h; ++y) {
            for (size_t x = 0; x < w; ++x) {
                putchar(px[(y * w + x) * 4] < 128 ? '1' : '0');
            }
            putchar('\n');
        }
        free(px);
    }
    return 0;
}
