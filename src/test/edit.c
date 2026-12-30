/* Host regression test for edit.h and for Notes, which uses all of it. Random
 * edits are compared with a plain model, and undoing or redoing all of them
 * has to give the first and the last text again. Notes is run with a FIFO for
 * a keyboard and a mocked ioctl that notes what is drawn.
 * Usage: edit <scratch dir> */
#define _GNU_SOURCE
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/wait.h>
#define INPUT_DIR "input"
#define DIR_NOTES "notes"
#define CLIPBOARD "clipboard"
static int fixture_ioctl(int, unsigned long, ...);
#define ioctl fixture_ioctl
#define main notes_main
#include "../ui/notes.c"
#undef main
#undef ioctl

static int updates, tallest, field_flashes, note_flashes, page_flashes;
static int fixture_ioctl(int fd, unsigned long request, ...) {
    (void)fd;
    va_list a; va_start(a, request); void *p = va_arg(a, void *); va_end(a);
    if (request == EVIOCGBIT(EV_KEY, KEY_MAX / 8 + 1)) { memset(p, 0xFF, KEY_MAX / 8 + 1); return 0; }
    if (request == EVIOCGKEY(KEY_MAX / 8 + 1)) { memset(p, 0, KEY_MAX / 8 + 1); return 0; }
    if (request == MXCFB_SEND_UPDATE_PW4) {
        struct mxcfb_update_data_pw4 *u = p;
        if (u->waveform == WF_GC16 && u->mode == 1) {
            if (u->region.left == MARGIN && u->region.top == FIELD_Y &&
                u->region.width == (unsigned)(W - 2 * MARGIN) && u->region.height == FIELD_H)
                field_flashes++;
            if (u->region.left == 0 && u->region.top >= ED_TOP &&
                u->region.width == (unsigned)W && u->region.height < (unsigned)H)
                note_flashes++;
            if (u->region.left == 0 && u->region.top == 0 &&
                u->region.width == (unsigned)W && u->region.height == (unsigned)H)
                page_flashes++;
        }
        return 0;
    }
    if (request == MXCFB_SEND_UPDATE) {
        struct mxcfb_update_data *u = p;
        if (u->waveform == WF_A2) { updates++; if ((int)u->region.height > tallest) tallest = u->region.height; }
        return 0;
    }
    return 0;
}
static unsigned checks;
static void check(int ok, const char *what) {
    checks++;
    if (!ok) { fprintf(stderr, "FAIL: %s\n", what); exit(1); }
}

static char buf[64];
static editor t;
static int k(int c, int mods) { return edit_key(&t, c, mods, 0); }
static void type(const char *s) { while (*s) k(*s++, 0); }
static int is(const char *s, int at, int mark) { return !strcmp(buf, s) && t.len == (int)strlen(s) && t.at == at && t.mark == mark; }

static void keys(void) {
    strcpy(buf, "one two");
    edit_begin(&t, buf, sizeof buf, 0);
    check(is("one two", 7, 7), "the cursor starts at the end");
    k(HK_LEFT, MOD_CTRL); type("a "); check(is("one a two", 6, 6), "typing in the middle");
    k('z', MOD_CTRL); check(is("one two", 4, 4), "undo takes the word back");
    k('y', MOD_CTRL); check(is("one a two", 6, 6), "redo");
    k('z', MOD_CTRL); k('Z', MOD_CTRL | MOD_SHIFT); check(is("one a two", 6, 6), "redo the other way");
    k(HK_HOME, 0); k(HK_RIGHT, MOD_CTRL | MOD_SHIFT); check(is("one a two", 3, 0), "selecting a word");
    check(k('c', MOD_CTRL) == EDIT_NO && is("one a two", 3, 0), "copying changes nothing");
    k(HK_RIGHT, 0); check(is("one a two", 3, 3), "right goes to the end of the selection");
    k(HK_END, 0); k('v', MOD_CTRL); check(is("one a twoone", 12, 12), "paste");
    k('a', MOD_CTRL); check(is("one a twoone", 12, 0), "select all");
    type("x"); check(is("x", 1, 1), "typing replaces the selection");
    k('z', MOD_CTRL); check(is("one a twoone", 12, 0), "undo brings it back, selected");
    k('x', MOD_CTRL); check(is("", 0, 0), "cut");
    k(HK_INSERT, MOD_SHIFT); check(is("one a twoone", 12, 12), "paste the other way");
    k(HK_BACK, MOD_CTRL); check(is("one a ", 6, 6), "erasing a word");
    k(HK_HOME, 0); k(HK_DELETE, 0); check(is("ne a ", 0, 0), "delete forwards");
    k(HK_DELETE, MOD_CTRL); check(is(" a ", 0, 0), "and a word forwards");
    check(k(HK_BACK, 0) == EDIT_NO && k(HK_LEFT, 0) == EDIT_NO && k('q', MOD_CTRL) == EDIT_NO && k('q', MOD_ALT) == EDIT_NO && k(HK_F1, 0) == EDIT_NO, "nothing to do is nothing changed");
    clip_put("a\nb\tc\033[0m\177é", 12);
    k('a', MOD_CTRL); k('v', MOD_CTRL); check(!strcmp(buf, "a b c[0mé"), "pasted text is made safe for one line");
    k(HK_LEFT, 0); k(HK_BACK, 0); check(!strcmp(buf, "a b c[0é"), "é is one letter to the cursor");
    k('a', MOD_CTRL);
    check(edit_key(&t, 'c', MOD_CTRL, 1) == EDIT_NO && edit_key(&t, 'x', MOD_CTRL, 1) == EDIT_NO && t.len, "a password can't be copied or cut");
    char c[64];
    check(clip_get(c, sizeof c, 1) == 10 && !memcmp(c, "a\nb c[0mé", 10), "and the clipboard is as it was");
    edit_end(&t);
    strcpy(buf, "");
    edit_begin(&t, buf, 6, 0);
    clip_put("abcdé", 6);
    check(clip_get(c, 5, 0) == 4 && !memcmp(c, "abcd", 4), "clipboard byte limit keeps complete UTF-8 characters");
    k('v', MOD_CTRL); check(!strcmp(buf, "abcd"), "a full box takes whole letters only");
    type("xyz"); check(!strcmp(buf, "abcdx"), "and stops when full");
    edit_end(&t);
}

static void random_edits(void) {
    static char s[3000], first[3000], model[8000], ins[12];
    for (unsigned seed = 1; seed <= 200; seed++) {
        srand(seed);
        strcpy(s, "Größe, naïve 1 two\nthree"); strcpy(first, s); strcpy(model, s);
        editor *e = &t;
        edit_begin(e, s, sizeof s, 1);
        for (int i = 0; i < 90; i++) {
            static const int move[] = {HK_LEFT, HK_RIGHT, HK_HOME, HK_END, HK_LEFT, HK_RIGHT};
            int way = rand() % 10;
            if (way < 4) { edit_key(e, move[rand() % 6], rand() % 4, 0); continue; }
            int a = edit_a(e), b = edit_b(e), n = 0;
            if (way < 7) { n = 1; ins[0] = "ab c"[rand() % 4]; edit_key(e, ins[0], 0, 0); }
            else if (way < 8) { strcpy(ins, "é\n€"); n = strlen(ins); edit_insert(e, ins, n, EDIT_OTHER); }
            else if (way < 9) { if (a == b) a = edit_prev(e, a); edit_key(e, HK_BACK, 0, 0); }
            else { if (a == b) b = edit_next(e, b); edit_key(e, HK_DELETE, 0, 0); }
            memmove(model + a + n, model + b, strlen(model + b) + 1);
            memcpy(model + a, ins, n);
            if (strcmp(s, model) || e->len != (int)strlen(model) || (e->s[e->at] & 0xC0) == 0x80) check(0, "random edits match the model");
        }
        while (edit_undo(e)) {}
        if (strcmp(s, first)) check(0, "undoing everything gives the first text");
        while (edit_redo(e)) {}
        if (strcmp(s, model) || e->len != (int)strlen(model)) check(0, "redoing everything gives the last text");
        for (int i = 0; i < 300; i++) { edit_key(e, i % 2 ? HK_LEFT : 'q', 0, 0); }
        if (e->nsteps > EDIT_STEPS || e->done != e->nsteps) check(0, "only so many steps are kept");
        edit_end(e);
    }
    check(1, "random edits");
}

static int kb = -1;
static void raw(int code, int value) {
    struct input_event e = {.type = EV_KEY, .code = code, .value = value};
    if (write(kb, &e, sizeof e) != sizeof e) exit(2);
}
static void tap_(int mod, int code) { if (mod) raw(mod, 1); raw(code, 1); raw(code, 0); if (mod) raw(mod, 0); }
static const char *saved(void) {
    static char s[4000];
    FILE *f = fopen("notes/n.txt", "r");
    size_t n = f ? fread(s, 1, sizeof s - 1, f) : 0;
    s[n] = 0;
    if (f) fclose(f);
    return s;
}
static void put(const char *s) { FILE *f = fopen("notes/n.txt", "w"); fputs(s, f); fclose(f); }
static void shot(const char *name) {
    FILE *f = fopen(name, "w");
    fprintf(f, "P5 %d %d 255\n", W, H);
    for (int y = 0; y < H; y++) fwrite(fb + y * PITCH, 1, W, f);
    fclose(f);
}

static void in_notes(void) {
    mkdir("notes", 0700); mkdir("input", 0700);
    if (mkfifo("input/event3", 0600)) exit(2);
    kb = open("input/event3", O_RDWR | O_NONBLOCK);
    input_open();
    check(keyboards() == 1, "the keyboard is there");
    put("first line\nsecond\nthird line here");
    tap_(0, KEY_UP); tap_(0, KEY_X); tap_(0, KEY_UP); tap_(0, KEY_HOME); tap_(0, KEY_Y); tap_(0, KEY_DOWN); tap_(0, KEY_DOWN); tap_(0, KEY_ENTER); tap_(0, KEY_ESC);
    edit("n.txt");
    check(!strcmp(saved(), "yfirst line\nsecondx\nt\nhird line here"), "up, down, Home and Enter in a note");
    tap_(KEY_LEFTCTRL, KEY_A); tap_(KEY_LEFTCTRL, KEY_X); tap_(KEY_LEFTCTRL, KEY_V); tap_(KEY_LEFTCTRL, KEY_V); tap_(KEY_LEFTCTRL, KEY_Z); tap_(KEY_LEFTCTRL, KEY_HOME); tap_(KEY_LEFTSHIFT, KEY_DOWN); tap_(0, KEY_DELETE); tap_(0, KEY_ESC);
    edit("n.txt");
    check(!strcmp(saved(), "secondx\nt\nhird line here"), "cut, paste, undo and selecting a line");

    /* Drawing: the page as it is after changes has to be what it would be if
     * all of it were drawn, and a letter may only draw its own line. */
    char *s = text_buf;
    s[0] = 0;
    for (int i = 0; i < 30; i++) sprintf(s + strlen(s), "Line %d of a note that is long enough to wrap around the edge of the page at least once.\n", i);
    edit_end(&ed); edit_begin(&ed, s, MAXTEXT, 1);
    want_keys = 1;
    top_line = 0; editor_frame();
    unsigned char *want = malloc((size_t)PITCH * H), *got = malloc((size_t)PITCH * H);
    static const int ks[] = {HK_UP, HK_UP, HK_LEFT, HK_PGUP, 'b', ' ', HK_END, 'd', HK_ENTER, HK_BACK, HK_DOWN, HK_HOME, HK_DELETE, HK_PGDN, HK_RIGHT, 'z'};
    int tall = 0;
    srand(5);
    for (int i = 0; i < 400; i++) {
        int c = ks[rand() % 16], mods = c >= HK_UP && c <= HK_END ? rand() % 2 : 0;
        int hidden = top_line;
        if (!note_key(c, mods)) continue;
        int r0 = MAXROWS, r1 = -1;
        lay_out(); draw_rows(&r0, &r1);
        if (c == 'b' && hidden == top_line && r1 - r0 > tall && !(mods || edit_a(&ed) != edit_b(&ed))) tall = r1 - r0;
        int cl = caret_line();
        if (cl < top_line || cl >= top_line + rows_shown()) check(0, "the cursor stays on the page");
        memcpy(got, fb, (size_t)PITCH * H);
        draw_rows(&(int){0}, &(int){MAXROWS});
        if (memcmp(got, fb, (size_t)PITCH * H)) { shot("bad.pgm"); check(0, "drawing what changed gives the whole page"); }
    }
    check(1, "drawing what changed gives the whole page");
    free(want); free(got);

    put("The quick brown fox jumps over the lazy dog.\nA second line.");
    updates = tallest = 0;
    for (int i = 0; i < 20; i++) tap_(0, KEY_A);
    tap_(0, KEY_ESC);
    edit("n.txt");
    check(updates <= 1 && strlen(saved()) == 79, "letters that wait are drawn together, or not at all when leaving");

    strcpy(s, "Notes with a cursor in the middle,\na selection over two\nlines, and accents: café, Größe, ŷÅg.\n\nThe last line.");
    edit_end(&ed); edit_begin(&ed, s, MAXTEXT, 1); top_line = 0;
    ed.at = 56; ed.mark = 40; editor_frame(); shot("a.pgm");
    char b[200] = "https://example.com/a/rather/long/address/that/does/not/fit";
    header("Go to"); edit_end(&ed); edit_begin(&ed, b, sizeof b, 0); ed.at = 12; ed.mark = 8; field_draw(&ed, 0, 0);
    shot("b.pgm");
    edit_end(&ed);
}

/* Typed on the on-screen keyboard of a PW4, where nothing is redrawn once
 * typing pauses, a note still has to be saved soon after the pause. Another
 * process types, waits, looks at the file and only then leaves the note. */
static void saves_at_a_pause(void) {
    int p[2], st = 1;
    if (pipe(p)) exit(2);
    fcntl(p[0], F_SETFL, O_NONBLOCK);
    touchfd = p[0];
    tx0 = ty0 = 0; tx1 = W - 1; ty1 = H - 1;
    board_is_pw4 = pw4_release = 1;
    first_page_pending = 0;
    pages_since_flash = 0;
    note_flashes = page_flashes = 0;
    press_on((rect){MARGIN, 190, 300, 100});
    press_forget();
    mkdir("notes", 0700);
    put("ab");
    kb_layout();
    rect r = kb_keys[0].r, spots[2] = {r, back_btn};
    pid_t pid = fork();
    if (!pid) {
        int kept = 0;
        for (int i = 0; i < 2; i++) {
            usleep(300000);
            struct input_event e[] = {
                {.type = EV_ABS, .code = ABS_MT_TRACKING_ID, .value = i + 1}, {.type = EV_ABS, .code = ABS_MT_POSITION_X, .value = spots[i].x + spots[i].w / 2},
                {.type = EV_ABS, .code = ABS_MT_POSITION_Y, .value = spots[i].y + spots[i].h / 2}, {.type = EV_SYN, .code = SYN_REPORT},
                {.type = EV_ABS, .code = ABS_MT_TRACKING_ID, .value = -1}, {.type = EV_SYN, .code = SYN_REPORT}};
            if (write(p[1], e, sizeof e) != sizeof e) _exit(2);
            if (i) break;
            for (int t = 0; t < 80 && !kept; t++) { usleep(100000); kept = strlen(saved()) == 3; }
        }
        _exit(!kept);
    }
    edit("n.txt");
    check(strlen(saved()) == 3, "a tapped key is typed");
    check(waitpid(pid, &st, 0) == pid && st == 0, "a note is saved within 8 seconds of the last key");
    check(page_flashes == 1, "opening Notes after discarded feedback flashes the new page");
    check(note_flashes == 1, "Notes settles the changed row once after typing pauses");
    close(p[0]); close(p[1]);
    touchfd = -1;
    board_is_pw4 = 0;
}

/* A burst of touchscreen keys followed by a pause gets one local GC16
 * cleanup. Typing again afterwards and pressing Done still works. */
static void field_settles_at_a_pause(void) {
    int p[2], st = 1;
    if (pipe(p)) exit(2);
    fcntl(p[0], F_SETFL, O_NONBLOCK);
    touchfd = p[0];
    tx0 = ty0 = 0; tx1 = W - 1; ty1 = H - 1;
    board_is_pw4 = pw4_release = 1;
    last_type_frame_ms = mono_ms();
    check(type_settle_wait(1) > 0 && !type_settle_ready(1), "an early loop wake is not a typing pause");
    last_type_frame_ms = mono_ms() - 2100;
    t_down = 1;
    check(type_settle_wait(1) == -1 && !type_settle_ready(1), "a held touch delays typing cleanup");
    t_down = 0;
    check(type_settle_ready(1), "cleanup is due only after the quiet period");
    kb_sym = kb_shift = 0;
    kb_layout();
    rect spots[] = {kb_keys[0].r, kb_keys[1].r, kb_keys[2].r, kb_keys[3].r, kb_keys[kb_nkeys - 1].r};
    field_flashes = 0;
    pid_t pid = fork();
    if (pid == 0) {
        for (int i = 0; i < (int)(sizeof spots / sizeof spots[0]); i++) {
            usleep(i == 3 ? 2600000 : 100000);
            rect r = spots[i];
            struct input_event e[] = {
                {.type = EV_ABS, .code = ABS_MT_TRACKING_ID, .value = i + 1},
                {.type = EV_ABS, .code = ABS_MT_POSITION_X, .value = r.x + r.w / 2},
                {.type = EV_ABS, .code = ABS_MT_POSITION_Y, .value = r.y + r.h / 2},
                {.type = EV_SYN, .code = SYN_REPORT},
                {.type = EV_ABS, .code = ABS_MT_TRACKING_ID, .value = -1},
                {.type = EV_SYN, .code = SYN_REPORT}};
            if (write(p[1], e, sizeof e) != sizeof e) _exit(2);
        }
        _exit(0);
    }
    if (pid < 0) exit(2);
    char text[16] = "";
    check(text_entry("Go to", "Address", text, sizeof text, 0) == 1 && !strcmp(text, "1234"),
          "fast on-screen typing and Enter work across a cleanup pause");
    check(waitpid(pid, &st, 0) == pid && st == 0, "touch producer exited");
    check(field_flashes == 1, "one field-only GC16 flash after the pause");
    close(p[0]); close(p[1]);
    touchfd = -1;
    board_is_pw4 = 0;
}

int main(int argc, char **argv) {
    if (argc != 2 || chdir(argv[1])) return 2;
    board_is_pw4 = 0;
    W = 1072; H = 1448; PITCH = 1088;
    fb = calloc((size_t)PITCH, H);
    if (!fb || fonts_load()) return 2;
    keys();
    random_edits();
    saves_at_a_pause();
    field_settles_at_a_pause();
    in_notes();
    printf("edit: %u checks passed\n", checks);
    return 0;
}
