#include "video_layout.h"

#include <stdint.h>

video_rect video_guest_viewport(int guest_width, int guest_height, video_rect available)
{
    if (guest_width <= 0 || guest_height <= 0 || available.w <= 0 || available.h <= 0)
        return (video_rect){0};

    int w = available.w, h = available.h;
    if ((int64_t)w * guest_height <= (int64_t)h * guest_width)
        h = (int)((int64_t)w * guest_height / guest_width);
    else
        w = (int)((int64_t)h * guest_width / guest_height);
    if (w == 0) w = 1;
    if (h == 0) h = 1;
    return (video_rect){available.x + (available.w - w) / 2, available.y + (available.h - h) / 2, w, h};
}

int video_viewport_contains(video_rect view, int window_w, int window_h,
                            int output_w, int output_h, double x, double y)
{
    if (window_w <= 0 || window_h <= 0 || output_w <= 0 || output_h <= 0 ||
        x < 0 || y < 0 || x >= window_w || y >= window_h) return 0;

    /* Compare against the same half-open pixel boundaries used for drawing. */
    return x * output_w >= (double)view.x * window_w &&
           x * output_w < ((double)view.x + view.w) * window_w &&
           y * output_h >= (double)view.y * window_h &&
           y * output_h < ((double)view.y + view.h) * window_h;
}
