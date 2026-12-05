#ifndef BEBOX_DISPLAY_PREFERENCES_H
#define BEBOX_DISPLAY_PREFERENCES_H

typedef enum { VIDEO_FIT, VIDEO_INTEGER, VIDEO_ORIGINAL, VIDEO_SIZING_COUNT } video_sizing;
typedef enum { VIDEO_AUTOMATIC, VIDEO_NEAREST, VIDEO_LINEAR, VIDEO_FILTER_COUNT } video_filter;

typedef struct {
    video_sizing sizing;
    video_filter filter;
} video_preferences;

/* The instance's existing lock protects writes. Missing or unknown values use defaults. */
video_preferences bebox_instance_load_display(const char *directory);
int bebox_instance_save_display(const char *directory, video_preferences preferences);

#endif
