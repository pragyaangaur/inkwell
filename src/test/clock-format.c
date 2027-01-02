#include "../ui/clockformat.h"
#include <assert.h>

static void expect_time(int hour, int minute, int twelve, const char *expected) {
    struct tm tm = {.tm_hour = hour, .tm_min = minute};
    char out[16];
    clock_text(out, sizeof out, &tm, twelve);
    assert(strcmp(out, expected) == 0);
}

int main(void) {
    assert(!clock_12h());
    expect_time(0, 5, 0, "00:05");
    expect_time(13, 27, 0, "13:27");
    expect_time(0, 5, 1, "12:05 AM");
    expect_time(1, 27, 1, "1:27 AM");
    expect_time(12, 0, 1, "12:00 PM");
    expect_time(13, 27, 1, "1:27 PM");
    expect_time(23, 59, 1, "11:59 PM");
    assert(clock_save(1) == 0);
    assert(clock_12h());
    assert(clock_save(0) == 0);
    assert(!clock_12h());
    FILE *f = fopen(CLOCK_FORMAT_FILE, "w");
    assert(f);
    fputs("invalid\n", f);
    assert(fclose(f) == 0);
    assert(!clock_12h());
    assert(unlink(CLOCK_FORMAT_FILE) == 0);
    printf("clock format: 12-hour/24-hour, noon, midnight and preference checks passed\n");
    return 0;
}
