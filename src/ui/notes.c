/* notes: plain text notes kept as files in /mnt/us/notes, so they can be read
 * from a computer too. A list of notes, newest first, and an editor with the
 * on-screen keyboard. Notes save when you leave the editor. */
#include "ui.h"
#include "clockformat.h"
#include <dirent.h>
#include <sys/stat.h>
#include <time.h>

#ifndef DIR_NOTES
#define DIR_NOTES "/mnt/us/notes"
#endif
#define MAXTEXT 16384

typedef struct { char file[64], title[96], preview[160]; time_t mtime; } note;
static note notes[200];
static int nnotes, scroll;

static int by_mtime(const void *a, const void *b) {
    time_t x = ((const note *)a)->mtime, y = ((const note *)b)->mtime;
    return x < y ? 1 : x > y ? -1 : 0;
}

static void load_list(void) {
    nnotes = 0;
    mkdir(DIR_NOTES, 0755);
    DIR *d = opendir(DIR_NOTES);
    struct dirent *e;
    while (d && (e = readdir(d)) && nnotes < 200) {
        int n = strlen(e->d_name);
        if (n < 5 || strcmp(e->d_name + n - 4, ".txt")) continue;
        note *t = &notes[nnotes];
        char path[160], buf[512] = "";
        snprintf(t->file, sizeof t->file, "%s", e->d_name);
        snprintf(path, sizeof path, DIR_NOTES "/%s", e->d_name);
        struct stat st;
        if (stat(path, &st)) continue;
        t->mtime = st.st_mtime;
        FILE *f = fopen(path, "r");
        int len = f ? fread(buf, 1, sizeof buf - 1, f) : 0;
        if (f) fclose(f);
        buf[len] = 0;
        char *nl = strchr(buf, '\n');
        if (nl) *nl = 0;
        snprintf(t->title, sizeof t->title, "%s", buf[0] ? buf : "Untitled");
        snprintf(t->preview, sizeof t->preview, "%s", nl ? nl + 1 : "");
        for (char *p = t->preview; *p; p++) if (*p == '\n') *p = ' ';
        nnotes++;
    }
    if (d) closedir(d);
    qsort(notes, nnotes, sizeof *notes, by_mtime);
}

/* ---- the list ------------------------------------------------------------------- */

#define LIST_Y 330
#define ROW_H 170
static rect new_btn, more_btn;

static int rows_fit(void) { return (H - LIST_Y - 60) / ROW_H; }
static rect row_rect(int i) { return (rect){MARGIN, LIST_Y + i * ROW_H, W - 2 * MARGIN, ROW_H}; }

static void draw_list(void) {
    header("Notes");
    new_btn = (rect){MARGIN, 190, 300, 100};
    pill(new_btn, "+ New note", 1);
    char count[32];
    snprintf(count, sizeof count, "%d note%s", nnotes, nnotes == 1 ? "" : "s");
    text_right(&f_ui, 34, W - MARGIN, 220, count, 0x60);
    if (!nnotes) {
        icon_page(W / 2, 640, 260);
        text_center(&f_serif_italic, 60, W / 2, 820, "An empty notebook", 0x30);
        text_center(&f_ui, 34, W / 2, 910, "Notes are saved as text files in /notes", 0x70);
    }
    int fit = rows_fit(), twelve = clock_12h();
    for (int i = 0; i < fit && scroll + i < nnotes; i++) {
        note *t = &notes[scroll + i];
        rect r = row_rect(i);
        char buf[200], when[64];
        text_fit(&f_serif_bold, 52, t->title, r.w - 20, buf, sizeof buf);
        text(&f_serif_bold, 52, r.x + 4, r.y + 18, buf, BLACK);
        struct tm *tm = localtime(&t->mtime);
        size_t used = strftime(when, sizeof when, "%-d %b, ", tm);
        clock_text(when + used, sizeof when - used, tm, twelve);
        int wx = text(&f_ui_bold, 28, r.x + 4, r.y + 96, when, 0x50) + 24;
        text_fit(&f_ui, 30, t->preview, r.x + r.w - wx, buf, sizeof buf);
        text(&f_ui, 30, wx, r.y + 94, buf, 0x70);
        fill(r.x, r.y + r.h - 2, r.w, 2, 0xC0);
    }
    more_btn = (rect){0, 0, 0, 0};
    if (nnotes > fit) {
        more_btn = (rect){W / 2 - 160, H - 120, 320, 84};
        pill(more_btn, scroll + fit < nnotes ? "More" : "Back to top", 0);
    }
    flip();
}

/* ---- the editor ------------------------------------------------------------------ */

static char text_buf[MAXTEXT];
static editor ed;
#define ED_Y 170
#define ED_TOP (ED_Y + 10)
#define ED_PX 40
#define ED_LINE 54
#define MAXROWS 40
static rect del_btn;

/* Where each line begins and how long it is, as wrapped on the screen. */
static short line_at[MAXTEXT + 1], line_len[MAXTEXT + 1];
static int nlines, top_line; /* top_line: the first on the screen */
static void add_line(const char *s, int n, void *v) {
    (void)v;
    line_at[nlines] = s - text_buf;
    line_len[nlines++] = n;
}
static int rows_shown(void) {
    int n = (kb_line() - 40 - ED_TOP) / ED_LINE;
    return n < MAXROWS ? n : MAXROWS;
}
static int caret_line(void) {
    int i = nlines - 1;
    while (i > 0 && line_at[i] > ed.at) i--;
    return i;
}
/* Wraps the text again and scrolls so that the cursor is on the screen. */
static void lay_out(void) {
    nlines = 0;
    text_wrap(&f_ui, ED_PX, text_buf, W - 2 * MARGIN, add_line, 0);
    if (!ed.len || text_buf[ed.len - 1] == '\n') add_line(text_buf + ed.len, 0, 0);
    int rows = rows_shown(), at = caret_line();
    if (top_line > nlines - rows) top_line = nlines - rows;
    if (top_line < 0) top_line = 0;
    if (top_line > at) top_line = at;
    if (top_line < at - rows + 1) top_line = at - rows + 1;
}

/* What each row shows, so that only the rows that changed are drawn: a whole
 * page takes far longer than the time between two letters. */
static unsigned row_shows[MAXROWS];
static unsigned row_now(int i) {
    if (i >= nlines) return 1;
    int a = line_at[i], b = a + line_len[i], s0 = edit_a(&ed), s1 = edit_b(&ed);
    unsigned h = 2166136261u;
    for (int k = a; k < b; k++) h = (h ^ (unsigned char)text_buf[k]) * 16777619u;
    int more[3] = {i == caret_line() ? ed.at - a : -1, s1 > a && s0 < b ? (s0 > a ? s0 - a : 0) : -1, s1 > a && s0 < b ? (s1 < b ? s1 - a : b - a) : -1};
    for (int k = 0; k < 3; k++) h = (h ^ (unsigned)(more[k] + 1)) * 16777619u;
    return h;
}
/* Draws the rows that changed, and those from r0 to r1 in any case. The rows
 * it drew are then from r0 to r1; there are none if r0 is past r1. */
static void draw_rows(int *r0, int *r1) {
    int rows = rows_shown(), a = rows, b = -1;
    for (int r = 0; r < rows; r++) {
        int i = top_line + r, y = ED_TOP + r * ED_LINE;
        unsigned now = row_now(i);
        if (now == row_shows[r] && (r < *r0 || r > *r1)) continue;
        row_shows[r] = now;
        fill(0, y, W, ED_LINE, WHITE);
        if (i < nlines) edit_line(&ed, line_at[i], line_at[i] + line_len[i], 0, ED_PX, MARGIN, y, ED_LINE, i == caret_line());
        if (r < a) a = r;
        b = r;
    }
    *r0 = a;
    *r1 = b;
}

/* The place in line i that is nearest to x. */
static int place_near(int i, int x) {
    if (i < 0) return 0;
    if (i >= nlines) return ed.len;
    int p = line_at[i], end = p + line_len[i], at = 0;
    if (i + 1 < nlines && line_at[i + 1] == end) end = edit_prev(&ed, end); /* its end belongs to the next line */
    while (p < end) {
        int k = edit_next(&ed, p), w = edit_width(&ed, p, k, 0, ED_PX);
        if (at + w / 2 >= x) break;
        at += w;
        p = k;
    }
    return p;
}
/* The keys that need to know the lines. edit_key has the others. */
static int note_key(int c, int mods) {
    static int goal = -1; /* where up and down aim for, through shorter lines */
    int shift = mods & MOD_SHIFT, i = caret_line(), by = 0;
    if (mods & (MOD_CTRL | MOD_ALT)) c = c == HK_ENTER ? K_NONE : c;
    else if (c == HK_HOME) { goal = -1; return edit_move(&ed, line_at[i], shift); }
    else if (c == HK_END) { goal = -1; return edit_move(&ed, place_near(i, 1 << 20), shift); }
    else if (c == HK_UP) by = -1;
    else if (c == HK_DOWN) by = 1;
    else if (c == HK_PGUP) by = 1 - rows_shown();
    else if (c == HK_PGDN) by = rows_shown() - 1;
    if (by) {
        if (goal < 0) goal = edit_width(&ed, line_at[i], ed.at, 0, ED_PX);
        if (by < -1 && i + by < 0) by = -i;
        if (by > 1 && i + by >= nlines) by = nlines - 1 - i;
        return edit_move(&ed, place_near(i + by, goal), shift);
    }
    goal = -1;
    if (c == HK_ENTER) return edit_insert(&ed, "\n", 1, EDIT_OTHER);
    return edit_key(&ed, c, mods, 0);
}

static void editor_frame(void) {
    header("Note");
    del_btn = (rect){W - MARGIN - 220, 40, 220, 80};
    pill(del_btn, "Delete", 0);
    kb_enter_label = "return";
    kb_shift = kb_sym = 0;
    if (kb_visible()) kb_draw();
    lay_out();
    draw_rows(&(int){0}, &(int){MAXROWS});
}

/* Returns 0 when the note is safely on the drive. */
static int save(const char *file) {
    char path[160];
    snprintf(path, sizeof path, DIR_NOTES "/%s", file);
    if (ed.len == 0) { unlink(path); sync(); return 0; }
    FILE *f = save_begin(path);
    if (f) fwrite(text_buf, 1, ed.len, f);
    return save_end(f, path, 1);
}

/* Saves on the way out of the editor, and says so if it didn't work, since
 * the owner would otherwise believe the note was kept. */
static void save_or_warn(const char *file) {
    if (save(file) == 0) return;
    toast("Couldn't save the note. Is the drive full?");
    sleep(3);
}

/* Typing is saved every so often too, so a flat battery or a crash loses
 * at most this many seconds of it. */
#define AUTOSAVE_S 20

/* Edits a note in place. A NULL file starts a new one. */
static void edit_note(const char *file) {
    char name[64];
    if (file) snprintf(name, sizeof name, "%s", file);
    else {
        time_t now = time(0);
        strftime(name, sizeof name, "note-%Y%m%d-%H%M%S.txt", localtime(&now));
    }
    char path[160];
    snprintf(path, sizeof path, DIR_NOTES "/%s", name);
    FILE *f = file ? fopen(path, "r") : 0;
    int len = 0;
    if (f) { len = fread(text_buf, 1, MAXTEXT - 1, f); fclose(f); }
    text_buf[len] = 0;
    edit_end(&ed);
    edit_begin(&ed, text_buf, MAXTEXT, 1);
    top_line = 0;
    editor_frame();
    flip();
    /* stale: changed, and not drawn yet. dirty: drawn, but only in black and
     * white, in the rows from band0 to band1. */
    int stale = 0, dirty = 0, unsaved = 0, failed = 0, band0 = MAXROWS, band1 = -1;
    time_t saved_at = time(0);
    for (;;) {
        if (stale && !events_waiting()) { /* letters that came together are drawn together */
            int r0 = MAXROWS, r1 = -1;
            lay_out();
            draw_rows(&r0, &r1);
            if (r0 <= r1) type_frame(0, ED_TOP + r0 * ED_LINE, W, (r1 - r0 + 1) * ED_LINE);
            if (r0 < band0) band0 = r0;
            if (r1 > band1) band1 = r1;
            stale = 0;
            dirty = 1;
        }
        /* Autosaving can wake the input loop before a display cleanup
         * is due. Keep its timer and the typing pause independent. */
        int settle = type_settle_wait(dirty);
        if (settle >= 0 && !advanced_display()) settle += 100;
        int autosave = unsaved ? (failed ? AUTOSAVE_S * 1000 : type_pause_ms() + 100) : -1;
        int delay = settle < 0 ? autosave : autosave < 0 ? settle : (settle < autosave ? settle : autosave);
        event e = input_wait(delay);
        if (unsaved && (e.type == EV_NONE || time(0) - saved_at >= AUTOSAVE_S) && time(0) - saved_at >= 5) {
            /* a pause in typing, or long enough since the last save (at most
             * one save every 5 s, to spare the flash) */
            failed = save(name) != 0; /* then only tried again now and then */
            if (!failed) unsaved = 0;
            saved_at = time(0);
        }
        if (e.type == EV_NONE) {
            if (dirty && !type_settle_ready(dirty)) continue;
            if (dirty && band0 <= band1) {
                if (!advanced_display()) { band0 = 0; band1 = rows_shown() - 1; }
                draw_rows(&band0, &band1);
                type_settle(0, ED_TOP + band0 * ED_LINE, W, (band1 - band0 + 1) * ED_LINE);
            }
            band0 = MAXROWS;
            band1 = -1;
            dirty = 0;
            continue;
        }
        if (e.type == EV_POWER) { save_or_warn(name); return; }
        if (e.type == EV_DOWN) {
            if (hit(back_btn, e.x, e.y)) press_on(back_btn);
            else if (hit(del_btn, e.x, e.y)) press_on(del_btn);
            else if (kb_visible()) kb_down(e.x, e.y);
            continue;
        }
        if (e.type != EV_TAP && e.type != EV_KEYPRESS && e.type != EV_KEYBOARD) continue;
        int tap = e.type == EV_TAP;
        if (tap ? hit(back_btn, e.x, e.y) : e.type == EV_KEYPRESS && e.x == HK_ESC) { press_forget(); save_or_warn(name); return; }
        /* A tap on the text brings the on-screen keyboard back, or puts it away. */
        if (e.type == EV_KEYBOARD || (tap && keyboards() && e.y > ED_TOP && e.y < kb_line() - 30)) {
            kb_forced = tap && !kb_forced;
            press_forget();
            editor_frame();
            flip();
            band0 = MAXROWS;
            band1 = -1;
            stale = dirty = 0;
            continue;
        }
        if (tap && hit(del_btn, e.x, e.y)) { press_forget(); ed.len = 0; save_or_warn(name); return; }
        int c = !tap ? e.x : kb_visible() ? kb_tap(e.x, e.y) : K_NONE;
        if (c == K_NONE) continue;
        if (stale) lay_out(); /* up and down need the lines as they are now */
        int did = note_key(c == K_BACK ? HK_BACK : c == K_ENTER ? HK_ENTER : c, tap ? 0 : e.y);
        if (did) stale = 1;
        if (did == EDIT_CHANGED) unsaved = 1;
    }
}

static void edit(const char *file) {
    want_keys = 1;
    kb_forced = 0;
    typing(1);
    edit_note(file);
    typing(0);
    want_keys = 0;
}

int main(void) {
    if (fb_open() || fonts_load()) return 1;
    input_open();
    load_list();
    draw_list();
    for (;;) {
        event e = input_wait(-1);
        if (e.type == EV_POWER) return 0;
        int fit = rows_fit();
        if (e.type == EV_DOWN) {
            if (hit(back_btn, e.x, e.y)) press_on(back_btn);
            else if (hit(new_btn, e.x, e.y)) press_on(new_btn);
            else if (more_btn.w && hit(more_btn, e.x, e.y)) press_on(more_btn);
            else for (int i = 0; i < fit && scroll + i < nnotes; i++) if (hit(row_rect(i), e.x, e.y)) press_on(row_rect(i));
            continue;
        }
        if (e.type != EV_TAP) continue;
        press_forget();
        if (hit(back_btn, e.x, e.y)) return 0;
        if (hit(new_btn, e.x, e.y)) { edit(0); load_list(); scroll = 0; draw_list(); continue; }
        if (more_btn.w && hit(more_btn, e.x, e.y)) { scroll = scroll + fit < nnotes ? scroll + fit : 0; draw_list(); continue; }
        int opened = 0;
        for (int i = 0; i < fit && scroll + i < nnotes; i++)
            if (hit(row_rect(i), e.x, e.y)) { edit(notes[scroll + i].file); load_list(); draw_list(); opened = 1; break; }
        if (!opened) press_off();
    }
}
