/* The owner's clock preference lives on the Kindle drive across updates. */
#ifndef CLOCKFORMAT_H
#define CLOCKFORMAT_H
#include "ui.h"
#include <time.h>

#ifndef CLOCK_FORMAT_FILE
#define CLOCK_FORMAT_FILE "/mnt/us/linux/clock-format"
#endif

static int clock_12h(void) {
    int hours = 24;
    FILE *f = fopen(CLOCK_FORMAT_FILE, "r");
    if (f) {
        if (fscanf(f, "%d", &hours) != 1) hours = 24;
        fclose(f);
    }
    return hours == 12;
}

static int clock_save(int twelve) {
    FILE *f = save_begin(CLOCK_FORMAT_FILE);
    if (f) fprintf(f, "%d\n", twelve ? 12 : 24);
    return save_end(f, CLOCK_FORMAT_FILE, 1);
}

static void clock_text(char *out, size_t n, const struct tm *tm, int twelve) {
    if (!tm) { if (n) out[0] = 0; return; }
    if (twelve) {
        int hour = tm->tm_hour % 12;
        snprintf(out, n, "%d:%02d %s", hour ? hour : 12, tm->tm_min,
                 tm->tm_hour < 12 ? "AM" : "PM");
    } else {
        strftime(out, n, "%H:%M", tm);
    }
}

/* Fit a longer 12-hour clock without colliding with neighbouring content. */
static int clock_size(font *f, int px, const char *text, int width) {
    int measured = text_width(f, px, text);
    if (measured > width) px = px * width / measured;
    while (px > 1 && text_width(f, px, text) > width) px--;
    return px;
}
#endif
