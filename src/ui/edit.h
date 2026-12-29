/* edit.h: text with a cursor in it, for text boxes, Notes and Quill: moving,
 * selecting, a clipboard that all apps share, undo and redo. ui.h includes
 * it. It only changes the text; edit_line and edit_draw_box draw it. */
#ifndef EDIT_H
#define EDIT_H

#ifndef CLIPBOARD
#define CLIPBOARD "/run/own/clipboard" /* gone after a restart */
#endif
#define EDIT_STEPS 100
#define EDIT_CLIP 16384

typedef struct { char *was, *now; int at, nwas, nnow, cursor, mark; } edit_step;
typedef struct {
    char *s;
    int max, lines;    /* its size with the end mark, and may it have lines */
    int len, at, mark; /* selected is what lies between at and mark */
    int from;          /* the first byte a one-line box shows */
    int kind;          /* what the last change was, to undo letters by the word */
    int nsteps, done;  /* the steps that can be undone, then those to redo */
    edit_step step[EDIT_STEPS];
} editor;
enum { EDIT_NO, EDIT_MOVED, EDIT_CHANGED };
enum { EDIT_OTHER, EDIT_TYPED, EDIT_ERASED };

static int edit_next(const editor *e, int i) {
    if (i < e->len) i++;
    while (i < e->len && (e->s[i] & 0xC0) == 0x80) i++;
    return i;
}
static int edit_prev(const editor *e, int i) {
    if (i > 0) i--;
    while (i > 0 && (e->s[i] & 0xC0) == 0x80) i--;
    return i;
}
/* A word is letters, digits and anything that isn't ASCII. */
static int edit_wordy(const editor *e, int i) {
    unsigned char c = e->s[i];
    return c >= 0x80 || c == '_' || (c >= '0' && c <= '9') || ((c | 32) >= 'a' && (c | 32) <= 'z');
}
static int edit_word(const editor *e, int i, int way) {
    if (way > 0) {
        while (i < e->len && !edit_wordy(e, i)) i++;
        while (i < e->len && edit_wordy(e, i)) i++;
    } else {
        while (i > 0 && !edit_wordy(e, i - 1)) i--;
        while (i > 0 && edit_wordy(e, i - 1)) i--;
    }
    return i;
}
static int edit_a(const editor *e) { return e->at < e->mark ? e->at : e->mark; }
static int edit_b(const editor *e) { return e->at > e->mark ? e->at : e->mark; }

static void edit_drop(editor *e, int from, int to) { /* forgets these steps */
    for (int i = from; i < to; i++) { free(e->step[i].was); free(e->step[i].now); }
    memmove(e->step + from, e->step + to, (e->nsteps - to) * sizeof *e->step);
    e->nsteps -= to - from;
}
static void edit_begin(editor *e, char *s, int max, int lines) {
    memset(e, 0, sizeof *e);
    e->s = s;
    e->max = max;
    e->lines = lines;
    e->at = e->mark = e->len = strlen(s);
}
static void edit_end(editor *e) { edit_drop(e, 0, e->nsteps); e->done = 0; }

static void edit_splice(editor *e, int at, int ndel, const char *ins, int n) {
    memmove(e->s + at + n, e->s + at + ndel, e->len - at - ndel + 1);
    memcpy(e->s + at, ins, n);
    e->len += n - ndel;
}
/* Puts ins, n bytes of it, in place of the bytes from a to b. */
static int edit_replace(editor *e, int a, int b, const char *ins, int n, int kind) {
    int room = e->max - 1 - (e->len - (b - a));
    if (n > room) for (n = room; n > 0 && (ins[n] & 0xC0) == 0x80;) n--; /* whole characters */
    if (a == b && n <= 0) return EDIT_NO;
    edit_drop(e, e->done, e->nsteps);
    edit_step *p = e->done ? &e->step[e->done - 1] : 0;
    char *more;
    if (p && kind == EDIT_TYPED && e->kind == kind && a == b && a == p->at + p->nnow && p->nnow &&
        !(p->now[p->nnow - 1] == ' ' && ins[0] != ' ') && (more = realloc(p->now, p->nnow + n))) {
        memcpy(more + p->nnow, ins, n);
        p->now = more;
        p->nnow += n;
    } else if (p && kind == EDIT_ERASED && e->kind == kind && !n && b == p->at && !p->nnow && (more = malloc(p->nwas + b - a))) {
        memcpy(more, e->s + a, b - a);
        memcpy(more + b - a, p->was, p->nwas);
        free(p->was);
        p->was = more;
        p->nwas += b - a;
        p->at = a;
    } else {
        if (e->done == EDIT_STEPS) { edit_drop(e, 0, 1); e->done--; }
        edit_step s = {malloc(b - a + 1), malloc(n + 1), a, b - a, n, e->at, e->mark};
        if (s.was && s.now) {
            memcpy(s.was, e->s + a, b - a);
            memcpy(s.now, ins, n);
            e->step[e->done++] = s;
            e->nsteps = e->done;
        } else { free(s.was); free(s.now); edit_end(e); } /* no memory: older steps no longer fit the text */
    }
    edit_splice(e, a, b - a, ins, n);
    e->at = e->mark = a + n;
    e->kind = kind;
    return EDIT_CHANGED;
}
static int edit_insert(editor *e, const char *ins, int n, int kind) { return edit_replace(e, edit_a(e), edit_b(e), ins, n, kind); }
static int edit_undo(editor *e) {
    e->kind = EDIT_OTHER;
    if (!e->done) return EDIT_NO;
    edit_step *p = &e->step[--e->done];
    edit_splice(e, p->at, p->nnow, p->was, p->nwas);
    e->at = p->cursor;
    e->mark = p->mark;
    return EDIT_CHANGED;
}
static int edit_redo(editor *e) {
    e->kind = EDIT_OTHER;
    if (e->done == e->nsteps) return EDIT_NO;
    edit_step *p = &e->step[e->done++];
    edit_splice(e, p->at, p->nwas, p->now, p->nnow);
    e->at = e->mark = p->at + p->nnow;
    return EDIT_CHANGED;
}
static int edit_move(editor *e, int to, int select) {
    int at = e->at, mark = e->mark;
    e->kind = EDIT_OTHER;
    e->at = to;
    if (!select) e->mark = to;
    return e->at != at || e->mark != mark ? EDIT_MOVED : EDIT_NO;
}

/* The clipboard as text that is safe to type, and how long it is. */
static int clip_get(char *out, int max, int lines) {
    int fd = open(CLIPBOARD, O_RDONLY | O_CLOEXEC), n = 0, k;
    char b[1024];
    while (fd >= 0 && n < max && (k = read(fd, b, sizeof b)) > 0)
        for (int i = 0; i < k && n < max; i++) {
            unsigned char c = b[i];
            if (c == '\t' || (c == '\n' && !lines)) c = ' ';
            if ((c >= ' ' && c != 127) || c == '\n') out[n++] = c;
        }
    if (fd >= 0) close(fd);
    /* A bounded clipboard may end halfway through a UTF-8 character. */
    if (n > 0) {
        int start = n - 1;
        while (start > 0 && (out[start] & 0xC0) == 0x80) start--;
        unsigned char lead = out[start];
        int bytes = lead < 0x80 ? 1 : lead < 0xE0 ? 2 : lead < 0xF0 ? 3 : 4;
        if (n - start < bytes) n = start;
    }
    return n;
}
static int clip_put(const char *s, int n) {
    int fd = open(CLIPBOARD, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) return 0;
    int ok = write(fd, s, n) == n;
    return close(fd) == 0 && ok;
}

/* A key from a real keyboard, or a character or HK_BACK from the one on the
 * screen. What is secret can't be copied. Enter, and moving between lines,
 * is up to the caller. */
static int edit_key(editor *e, int c, int mods, int secret) {
    int shift = mods & MOD_SHIFT, ctrl = mods & MOD_CTRL, a = edit_a(e), b = edit_b(e);
    if (mods & MOD_ALT) return EDIT_NO;
    int copy = ctrl && (c == HK_INSERT || (c | 32) == 'c'), cut = (ctrl && (c | 32) == 'x') || (shift && c == HK_DELETE);
    if (copy || cut) {
        if (secret || a == b || !clip_put(e->s + a, b - a)) return EDIT_NO;
        return cut ? edit_replace(e, a, b, "", 0, EDIT_OTHER) : EDIT_NO;
    }
    if ((ctrl && (c | 32) == 'v') || (shift && c == HK_INSERT)) {
        static char clip[EDIT_CLIP];
        int n = clip_get(clip, sizeof clip, e->lines);
        return n ? edit_insert(e, clip, n, EDIT_OTHER) : EDIT_NO;
    }
    switch (c) {
    case HK_LEFT: return edit_move(e, ctrl ? edit_word(e, e->at, -1) : a != b && !shift ? a : edit_prev(e, e->at), shift);
    case HK_RIGHT: return edit_move(e, ctrl ? edit_word(e, e->at, 1) : a != b && !shift ? b : edit_next(e, e->at), shift);
    case HK_HOME: return edit_move(e, 0, shift);
    case HK_END: return edit_move(e, e->len, shift);
    case HK_BACK:
        if (a == b) a = ctrl ? edit_word(e, a, -1) : edit_prev(e, a);
        return edit_replace(e, a, b, "", 0, a == b || ctrl || e->at != e->mark ? EDIT_OTHER : EDIT_ERASED);
    case HK_DELETE:
        if (a == b) b = ctrl ? edit_word(e, b, 1) : edit_next(e, b);
        return edit_replace(e, a, b, "", 0, EDIT_OTHER);
    }
    if (ctrl) switch (c | 32) {
    case 'a': {
        int was = e->mark != 0 || e->at != e->len;
        e->kind = EDIT_OTHER;
        e->mark = 0;
        e->at = e->len;
        return was ? EDIT_MOVED : EDIT_NO;
    }
    case 'z': return shift ? edit_redo(e) : edit_undo(e);
    case 'y': return edit_redo(e);
    default: return EDIT_NO;
    }
    if (c < ' ' || c > 126) return EDIT_NO;
    char one = (char)c;
    return edit_insert(e, &one, 1, EDIT_TYPED);
}

/* ---- drawing ---- */

/* The bytes from a to b as they show: dots if they are secret. */
static const char *edit_shown(const editor *e, int a, int b, int secret) {
    static char t[1024];
    int n = 0;
    for (int i = a; i < b && n < (int)sizeof t - 4;) {
        int k = edit_next(e, i);
        if (secret) { memcpy(t + n, "•", 3); n += 3; }
        else {
            if (k - i >= (int)sizeof t - n) break;
            memcpy(t + n, e->s + i, k - i); n += k - i;
        }
        i = k;
    }
    t[n] = 0;
    return t;
}
static int edit_width(const editor *e, int a, int b, int secret, int px) { return text_width(&f_ui, px, edit_shown(e, a, b, secret)); }

/* The bytes from a to b at x, y in a line lh high, with the selection white
 * on black, and the cursor if it is there. */
static void edit_line(const editor *e, int a, int b, int secret, int px, int x, int y, int lh, int cursor) {
    int s0 = edit_a(e), s1 = edit_b(e), cx = x;
    if (s0 < a) s0 = a;
    if (s0 > b) s0 = b;
    if (s1 < s0) s1 = s0;
    if (s1 > b) s1 = b;
    int x0 = text(&f_ui, px, x, y, edit_shown(e, a, s0, secret), BLACK), x1 = x0;
    if (s1 > s0) {
        x1 = x0 + edit_width(e, s0, s1, secret, px);
        fill(x0, y, x1 - x0, lh - 4, BLACK);
        text(&f_ui, px, x0, y, edit_shown(e, s0, s1, secret), WHITE);
    }
    text(&f_ui, px, x1, y, edit_shown(e, s1, b, secret), BLACK);
    if (!cursor) return;
    cx = e->at <= s0 ? x + edit_width(e, a, e->at, secret, px) : x1;
    fill(cx + (e->at < b ? -2 : 3), y + 4, 4, lh - 6, BLACK);
}

/* A box of one line, w wide, that follows the cursor through longer text. */
static void edit_draw_box(editor *e, int secret, int px, int x, int y, int lh, int w) {
    if (e->from > e->at) e->from = e->at;
    int wide = 0, to = e->at, from = e->at;
    while (from > e->from) {
        int k = edit_prev(e, from), one = edit_width(e, k, from, secret, px);
        if (wide + one > w) break;
        wide += one;
        from = k;
    }
    e->from = from;
    for (int k; to < e->len; to = k) {
        k = edit_next(e, to);
        int one = edit_width(e, to, k, secret, px);
        if (wide + one > w) break;
        wide += one;
    }
    while (to == e->len && e->from > 0) { /* room left over: show more of what is before */
        int k = edit_prev(e, e->from), one = edit_width(e, k, e->from, secret, px);
        if (wide + one > w) break;
        wide += one;
        e->from = k;
    }
    edit_line(e, e->from, to, secret, px, x, y, lh, 1);
}
#endif
