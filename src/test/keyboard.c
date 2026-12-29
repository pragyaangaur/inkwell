/* Host regression test for a real keyboard (keyboard.h) in the event queue,
 * the text entry screen and the Terminal's key codes. FIFOs stand in for the
 * input devices and a mocked ioctl says which of them has letters.
 * Usage: keyboard <scratch dir> */
#define _GNU_SOURCE
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
static char input_dir[300];
/* INPUT_DIR is glued to a literal, so the paths are relative to the scratch dir. */
#define INPUT_DIR "input"
static int fixture_ioctl(int, unsigned long, ...);
#define ioctl fixture_ioctl
#define main term_main
#include "../ui/term.c"
#undef main
#undef ioctl

static int letters = 1;
static unsigned char down[KEY_MAX / 8 + 1];
static int fixture_ioctl(int fd, unsigned long request, ...) {
    (void)fd;
    va_list a; va_start(a, request); unsigned char *p = va_arg(a, unsigned char *); va_end(a);
    if (request == EVIOCGBIT(EV_KEY, KEY_MAX / 8 + 1)) { memset(p, letters ? 0xFF : 0, KEY_MAX / 8 + 1); return 0; }
    if (request == EVIOCGKEY(KEY_MAX / 8 + 1)) { memcpy(p, down, sizeof down); return 0; }
    if (request == EVIOCGABS(ABS_MT_POSITION_X)) return -1;
    return 0;
}
static unsigned checks;
static void check(int ok, const char *what) {
    checks++;
    if (!ok) { fprintf(stderr, "FAIL: %s\n", what); exit(1); }
}
static int kb = -1;
static void plug(int n) {
    char p[64];
    snprintf(p, sizeof p, "input/event%d", n);
    if (mkfifo(p, 0600)) perror(p);
    kb = open(p, O_RDWR | O_NONBLOCK); /* both ends, so the reader finds a writer */
}
static void raw(int type, int code, int value) {
    struct input_event e = {.type = type, .code = code, .value = value};
    if (write(kb, &e, sizeof e) != sizeof e) exit(2);
}
static void key_(int code) { raw(EV_KEY, code, 1); raw(EV_KEY, code, 0); }
static void with(int mod, int code) { raw(EV_KEY, mod, 1); key_(code); raw(EV_KEY, mod, 0); }
static int next_key(int *mods) {
    event e = input_wait(0);
    if (mods) *mods = e.y;
    return e.type == EV_KEYPRESS ? e.x : -e.type;
}
/* What the Terminal sends its shell for the keys typed. */
static const char *sent(void) {
    static char out[64];
    static const short to[] = {K_ENTER, K_BACK, X_ESC, X_TAB, X_UP, X_DOWN, X_LEFT, X_RIGHT};
    int p[2];
    if (pipe2(p, O_NONBLOCK)) exit(2);
    master = p[1];
    event e;
    while ((e = input_wait(0)).type == EV_KEYPRESS) {
        typed_mods = e.y;
        send_key(e.x >= HK_ENTER && e.x <= HK_RIGHT ? to[e.x - HK_ENTER] : e.x);
    }
    ssize_t n = read(p[0], out, sizeof out - 1);
    out[n > 0 ? n : 0] = 0;
    close(p[0]); close(p[1]);
    master = -1;
    return out;
}

int main(int argc, char **argv) {
    if (argc != 2 || chdir(argv[1]) || mkdir("input", 0700)) return 2;
    board_is_pw4 = 0;
    W = 1072; H = 1448; PITCH = 1088;
    fb = calloc((size_t)PITCH, H);
    if (!fb || fonts_load()) return 2;
    int mods;

    input_open();
    check(keyboards() == 0 && kb_visible() && kb_line() == KB_TOP, "no keyboard: the on-screen one shows");
    check(input_wait(0).type == EV_NONE, "and nothing happens");
    want_keys = 1;
    letters = 0;
    plug(5);
    check(input_wait(0).type == EV_NONE && keyboards() == 0, "a device without letters is no keyboard");
    letters = 1;
    plug(3);
    check(input_wait(0).type == EV_KEYBOARD && keyboards() == 2, "one that arrives is noticed"); /* event5 has letters now too */
    check(!kb_visible() && kb_line() == H, "the on-screen keyboard hides");

    key_(KEY_A); with(KEY_LEFTSHIFT, KEY_A); with(KEY_RIGHTSHIFT, KEY_1); key_(KEY_SLASH); key_(KEY_SPACE); key_(KEY_BACKSLASH); with(KEY_LEFTSHIFT, KEY_GRAVE);
    static const int want[] = {'a', 'A', '!', '/', ' ', '\\', '~'};
    for (int i = 0; i < 7; i++) check(next_key(0) == want[i], "letters, shift and symbols");
    key_(KEY_CAPSLOCK); key_(KEY_Z); with(KEY_LEFTSHIFT, KEY_Z); key_(KEY_2); key_(KEY_CAPSLOCK); key_(KEY_Z);
    check(next_key(0) == 'Z' && next_key(0) == 'z' && next_key(0) == '2' && next_key(0) == 'z', "caps lock");
    key_(KEY_ENTER); key_(KEY_KP7); key_(KEY_KPDOT); key_(KEY_F1); key_(KEY_F12); key_(KEY_VOLUMEUP); key_(KEY_ESC);
    check(next_key(0) == HK_ENTER && next_key(0) == '7' && next_key(0) == '.' && next_key(0) == HK_F1 && next_key(0) == HK_F1 + 11 && next_key(0) == HK_ESC, "named keys, and an unknown one skipped");
    with(KEY_LEFTCTRL, KEY_C);
    check(next_key(&mods) == 'c' && mods == MOD_CTRL, "ctrl is passed along");
    raw(EV_KEY, KEY_LEFTSHIFT, 1); raw(EV_KEY, KEY_RIGHTSHIFT, 1); raw(EV_KEY, KEY_LEFTSHIFT, 0); key_(KEY_B); raw(EV_KEY, KEY_RIGHTSHIFT, 0);
    check(next_key(0) == 'B', "letting go of one shift keeps the other");
    raw(EV_KEY, KEY_X, 1); for (int i = 0; i < 20; i++) raw(EV_KEY, KEY_X, 2);
    check(next_key(0) == 'x' && next_key(0) == -EV_NONE, "repeats don't pile up behind a slow screen");
    raw(EV_KEY, KEY_LEFTSHIFT, 1); raw(EV_SYN, SYN_DROPPED, 0); key_(KEY_X);
    check(next_key(0) == 'x', "lost events don't leave shift stuck");
    for (int i = 0; i < 100; i++) key_(i % 2 ? KEY_O : KEY_K);
    int ok = 1;
    for (int i = 0; i < 100; i++) ok &= next_key(0) == (i % 2 ? 'o' : 'k');
    check(ok, "a hundred quick keys all arrive, in order");
    key_(KEY_A); input_drain();
    check(input_wait(0).type == EV_NONE, "drain drops them");
    want_keys = 0; last_input = 0; key_(KEY_A);
    check(input_wait(0).type == EV_NONE && last_input, "without want_keys typing only keeps it awake");
    want_keys = 1;

    exited = 0;
    key_(KEY_L); key_(KEY_S); key_(KEY_ENTER);
    check(!strcmp(sent(), "ls\r"), "terminal: a command");
    with(KEY_LEFTCTRL, KEY_C); with(KEY_LEFTALT, KEY_B); with(KEY_LEFTCTRL, KEY_LEFTBRACE);
    check(!strcmp(sent(), "\003\033b\033"), "terminal: ctrl and alt");
    key_(KEY_UP); key_(KEY_TAB); key_(KEY_ESC); key_(KEY_BACKSPACE); key_(KEY_HOME); key_(KEY_PAGEDOWN); key_(KEY_F1); key_(KEY_DELETE);
    check(!strcmp(sent(), "\033[A\t\033\177\033[H\033[6~\033OP\033[3~"), "terminal: arrows and the rest");
    app_cursor = 1; key_(KEY_LEFT);
    check(!strcmp(sent(), "\033OD"), "terminal: arrows in a full-screen program");

    char buf[16] = "ab";
    want_keys = 0;
    /* text_entry waits for good, so everything it needs is typed ahead, but a
     * key typed before want_keys is set would be dropped: they stay unread. */
    key_(KEY_BACKSPACE); with(KEY_LEFTSHIFT, KEY_C); key_(KEY_D); key_(KEY_ENTER);
    check(text_entry("T", "p", buf, sizeof buf, 0) == 1 && !strcmp(buf, "aCd"), "text entry: typing and Enter");
    check(want_keys == 0, "it leaves want_keys as it was");
    key_(KEY_E); key_(KEY_ESC);
    check(text_entry("T", "p", buf, sizeof buf, 1) == 0, "text entry: Esc goes back");
    for (int i = 0; i < 40; i++) key_(KEY_Z);
    key_(KEY_ENTER);
    check(text_entry("T", "p", buf, sizeof buf, 0) == 1 && strlen(buf) == sizeof buf - 1, "text entry: a full box takes no more");

    want_keys = 1;
    for (int i = 0; i < MAX_KEYBOARDS; i++) if (hw_kb[i].fd >= 0) { close(hw_kb[i].fd); hw_kb[i].fd = open("/dev/null", O_RDONLY); }
    check(input_wait(0).type == EV_KEYBOARD && keyboards() == 0 && kb_visible(), "one that leaves brings the on-screen keyboard back");
    check(input_wait(0).type == EV_NONE, "and is not read again");
    printf("keyboard: %u checks passed\n", checks);
    return 0;
}
