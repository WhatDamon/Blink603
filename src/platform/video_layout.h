#ifndef BEBOX_VIDEO_LAYOUT_H
#define BEBOX_VIDEO_LAYOUT_H

#include "config/display_preferences.h"

typedef struct {
    int x, y, w, h;
} video_rect;

video_rect video_guest_viewport(int guest_width, int guest_height, video_rect available);
video_rect video_scaled_viewport(int guest_width, int guest_height, video_rect available,
                                 video_sizing sizing, int *fallback);
video_filter video_effective_filter(video_preferences preferences, video_rect view,
                                    int guest_width, int guest_height, int fallback);
/* PixelArt eligibility on a renderer validated for this output size. */
int video_use_pixelart(video_preferences preferences, video_rect view, int guest_width, int guest_height,
                       int output_width, int output_height);
int video_viewport_contains(video_rect view, int window_w, int window_h,
                            int output_w, int output_h, double x, double y);

#endif
