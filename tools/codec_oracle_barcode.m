/*------------------------------------------------------------------------------
 * SGCL: a C++20 application platform
 * Copyright (c) 2022-2026 Sebastian Nibisz
 * SPDX-License-Identifier: Apache-2.0
 *------------------------------------------------------------------------------
 * The barcode oracle of the codec tests (macOS): the Vision framework's
 * reader (VNDetectBarcodesRequest), the system's own, of an image file.
 *
 *   codec_oracle_barcode <image>   a line a symbol found: its symbology
 *                                  (Vision's name, VNBarcodeSymbology...),
 *                                  a tab, the decoded text's UTF-8 in hex
 *                                  (payloadStringValue; empty when Vision
 *                                  gives no text)
 *   codec_oracle_barcode --batch <list> [symbologies]
 *                                  each image of the list (a path a line):
 *                                  "#<index>", then a line a symbol as
 *                                  above with a third column, its corners
 *                                  in pixels from the top left
 *                                  "x,y;x,y;x,y;x,y" (top left, top right,
 *                                  bottom right, bottom left); the request
 *                                  made once and, given, limited to the
 *                                  comma-separated Vision symbologies
 *                                  ("QR,EAN13")
 *   codec_oracle_barcode --list    the symbologies this system's Vision reads
 *
 * Built by the tests (tests/codec/oracle.h):
 *   cc -O2 -fobjc-arc tools/codec_oracle_barcode.m -framework Foundation -framework Vision -framework ImageIO -framework CoreGraphics
 * Nothing read (single image): "NONE" on stderr, exit 1.
 */
#import <Foundation/Foundation.h>
#import <ImageIO/ImageIO.h>
#import <Vision/Vision.h>

static void hex(NSData* d) {
    const uint8_t* p = d.bytes;
    for (NSUInteger i = 0; i < d.length; ++i) {
        printf("%02x", p[i]);
    }
}

static void line(VNBarcodeObservation* o, double w, double h, BOOL corners) {
    printf("%s\t", o.symbology.UTF8String);
    // the decoded text (payloadData is the symbol's raw codewords)
    NSData* data = o.payloadStringValue ? [o.payloadStringValue dataUsingEncoding:NSUTF8StringEncoding] : nil;
    if (data) {
        hex(data);
    }
    if (corners) {
        // Vision's points are normalized, the origin at the bottom left
        const CGPoint p[4] = {o.topLeft, o.topRight, o.bottomRight, o.bottomLeft};
        printf("\t");
        for (int i = 0; i < 4; ++i) {
            printf("%s%.2f,%.2f", i ? ";" : "", p[i].x * w, (1 - p[i].y) * h);
        }
    }
    printf("\n");
}

int main(int argc, char** argv) {
    @autoreleasepool {
        if (argc == 2 && strcmp(argv[1], "--list") == 0) {
            VNDetectBarcodesRequest* request = [[VNDetectBarcodesRequest alloc] init];
            NSError* error = nil;
            for (NSString* s in [request supportedSymbologiesAndReturnError:&error]) {
                printf("%s\n", s.UTF8String);
            }
            return 0;
        }
        if ((argc == 3 || argc == 4) && strcmp(argv[1], "--batch") == 0) {
            NSString* list = [NSString stringWithContentsOfFile:[NSString stringWithUTF8String:argv[2]] encoding:NSUTF8StringEncoding error:nil];
            VNDetectBarcodesRequest* request = [[VNDetectBarcodesRequest alloc] init];
            if (argc == 4) {
                NSMutableArray* wanted = [NSMutableArray array];
                for (NSString* s in [[NSString stringWithUTF8String:argv[3]] componentsSeparatedByString:@","]) {
                    [wanted addObject:[@"VNBarcodeSymbology" stringByAppendingString:s]];
                }
                request.symbologies = wanted;
            }
            NSUInteger index = 0;
            for (NSString* path in [list componentsSeparatedByString:@"\n"]) {
                if (path.length == 0) {
                    continue;
                }
                @autoreleasepool {
                    printf("#%lu\n", (unsigned long)index++);
                    NSURL* url = [NSURL fileURLWithPath:path];
                    double w = 0, h = 0;
                    CGImageSourceRef src = CGImageSourceCreateWithURL((__bridge CFURLRef)url, NULL);
                    if (src) {
                        NSDictionary* props = (__bridge_transfer NSDictionary*)CGImageSourceCopyPropertiesAtIndex(src, 0, NULL);
                        w = [props[(NSString*)kCGImagePropertyPixelWidth] doubleValue];
                        h = [props[(NSString*)kCGImagePropertyPixelHeight] doubleValue];
                        CFRelease(src);
                    }
                    VNImageRequestHandler* handler = [[VNImageRequestHandler alloc] initWithURL:url options:@{}];
                    NSError* error = nil;
                    if ([handler performRequests:@[ request ] error:&error]) {
                        for (VNBarcodeObservation* o in request.results) {
                            line(o, w, h, YES);
                        }
                    }
                    fflush(stdout);
                }
            }
            return 0;
        }
        if (argc != 2) {
            fprintf(stderr, "usage: codec_oracle_barcode <image> | --batch <list> [symbologies] | --list\n");
            return 2;
        }
        NSURL* url = [NSURL fileURLWithPath:[NSString stringWithUTF8String:argv[1]]];
        VNDetectBarcodesRequest* request = [[VNDetectBarcodesRequest alloc] init];
        VNImageRequestHandler* handler = [[VNImageRequestHandler alloc] initWithURL:url options:@{}];
        NSError* error = nil;
        if (![handler performRequests:@[request] error:&error] || request.results.count == 0) {
            fprintf(stderr, "NONE\n");
            return 1;
        }
        for (VNBarcodeObservation* o in request.results) {
            line(o, 0, 0, NO);
        }
    }
    return 0;
}
