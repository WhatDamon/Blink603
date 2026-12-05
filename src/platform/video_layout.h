#ifndef BEBOX_VIDEO_LAYOUT_H
#define BEBOX_VIDEO_LAYOUT_H

typedef struct {
    int x, y, w, h;
} video_rect;

video_rect video_guest_viewport(int guest_width, int guest_height, video_rect available);
int video_viewport_contains(video_rect view, int window_w, int window_h,
                            int output_w, int output_h, double x, double y);

#endif
