#import <AppKit/AppKit.h>
#import <CoreText/CoreText.h>

#include "system_text.h"
#include <math.h>
#include <string.h>

unsigned host_system_line(const char *text, size_t length, int title, uint32_t ink,
                         uint32_t *pixels, unsigned stride, unsigned width, unsigned height, unsigned scale)
{
    @autoreleasepool {
        NSString *string = [[NSString alloc] initWithBytes:text length:length encoding:NSUTF8StringEncoding];
        if (!string) return 0;
        NSFont *font = title ? [NSFont boldSystemFontOfSize:19] : [NSFont systemFontOfSize:13];
        NSColor *color = [NSColor colorWithSRGBRed:((ink >> 16) & 255) / 255.0
                                           green:((ink >> 8) & 255) / 255.0
                                            blue:(ink & 255) / 255.0 alpha:1];
        NSAttributedString *attributed = [[NSAttributedString alloc]
            initWithString:string attributes:@{NSFontAttributeName:font, NSForegroundColorAttributeName:color}];
        CTLineRef line = CTLineCreateWithAttributedString((__bridge CFAttributedStringRef)attributed);
        CGFloat ascent, descent;
        const double advance = CTLineGetTypographicBounds(line, &ascent, &descent, NULL);
        if (pixels && width && height) {
            CGColorSpaceRef space = CGColorSpaceCreateDeviceRGB();
            CGContextRef context = CGBitmapContextCreate(pixels, width * scale, height * scale, 8,
                (size_t)stride * sizeof *pixels, space, kCGBitmapByteOrder32Host | kCGImageAlphaNoneSkipFirst);
            CGColorSpaceRelease(space);
            if (context) {
                const CGFloat line_height = title ? 24 : 16;
                CGContextScaleCTM(context, scale, scale);
                CGContextSetTextPosition(context, 0, height - (line_height + ascent - descent) / 2);
                CTLineDraw(line, context);
                CGContextRelease(context);
            }
        }
        CFRelease(line);
        return advance > 0 ? (unsigned)ceil(advance) : 0;
    }
}

size_t host_system_grapheme(const char *text, size_t offset, int direction)
{
    @autoreleasepool {
        NSString *line = @(text);
        if (!line) return offset;
        NSString *prefix = [[NSString alloc] initWithBytes:text length:offset encoding:NSUTF8StringEncoding];
        if (!prefix) return offset;
        const NSUInteger index = prefix.length;
        if ((!index && direction < 0) || (index >= line.length && direction > 0)) return offset;
        const NSRange cluster = [line rangeOfComposedCharacterSequenceAtIndex:direction < 0 ? index - 1 : index];
        const NSUInteger target = direction < 0 ? cluster.location : NSMaxRange(cluster);
        return [[line substringToIndex:target] lengthOfBytesUsingEncoding:NSUTF8StringEncoding];
    }
}

int host_system_text_contains(const char *text, const char *query)
{
    @autoreleasepool {
        NSString *line = @(text), *needle = @(query);
        return line && needle && [line rangeOfString:needle options:NSCaseInsensitiveSearch].location != NSNotFound;
    }
}
