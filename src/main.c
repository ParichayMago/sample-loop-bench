#define SDL_MAIN_HANDLED
#include <SDL.h>
#include <gtk/gtk.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "looper.h"

#define PAD_X 14.0     /* room to grab a marker sitting on the first or last frame */
#define FLAG_Y 4.0
#define FLAG_H 18.0
#define WAVE_TOP 28.0
#define RULER_H 24.0
#define GRAB_PX 7.0
#define DRAG_START_PX 4.0 /* a press that moves less than this is a click */

enum { MARK_NONE, MARK_START, MARK_END };

typedef struct {
    Sample sample;
    Player player; /* guarded by the audio device lock once `dev` is open */
    SDL_AudioDeviceID dev;
    char audio_err[256];

    GtkWidget *window, *area, *status, *loop_info;
    guint tick_id;

    long loop_start, loop_end;
    long printed_start, printed_end;
    int selected; /* marker the arrow keys move */
    int drag;
    gboolean drag_moved;
    double press_x;

    float *pk_min, *pk_max; /* per-column extremes of the waveform */
    int pk_cols;
    float peak;
} App;

static void lock_audio(App *a)
{
    if (a->dev)
        SDL_LockAudioDevice(a->dev);
}

static void unlock_audio(App *a)
{
    if (a->dev)
        SDL_UnlockAudioDevice(a->dev);
}

static void audio_cb(void *userdata, Uint8 *stream, int len)
{
    App *a = userdata;
    player_render(&a->player, (float *)stream,
                  len / (int)(sizeof(float) * (size_t)a->sample.channels));
}

static void open_audio(App *a)
{
    SDL_AudioSpec want;

    if (SDL_Init(SDL_INIT_AUDIO) < 0) {
        snprintf(a->audio_err, sizeof a->audio_err, "%s", SDL_GetError());
        return;
    }
    SDL_zero(want);
    want.freq = a->sample.rate;
    want.format = AUDIO_F32SYS;
    want.channels = (Uint8)a->sample.channels;
    want.samples = 512;
    want.callback = audio_cb;
    want.userdata = a;
    a->dev = SDL_OpenAudioDevice(NULL, 0, &want, NULL, 0);
    if (!a->dev)
        snprintf(a->audio_err, sizeof a->audio_err, "%s", SDL_GetError());
}

/* ---- geometry ---------------------------------------------------------- */

static double wave_width(App *a)
{
    double w = gtk_widget_get_allocated_width(a->area) - 2 * PAD_X;
    return w < 1 ? 1 : w;
}

static double frame_to_x(App *a, long frame)
{
    return PAD_X + (double)frame * wave_width(a) / (double)a->sample.nframes;
}

static long x_to_frame(App *a, double x)
{
    return lround((x - PAD_X) * (double)a->sample.nframes / wave_width(a));
}

static double marker_x(App *a, int which)
{
    return frame_to_x(a, which == MARK_START ? a->loop_start : a->loop_end);
}

/* The flags point away from the loop, and flip inward at the window edge. */
static void flag_span(App *a, int which, double *x0, double *w)
{
    double x = marker_x(a, which);
    double total = gtk_widget_get_allocated_width(a->area);

    if (which == MARK_START) {
        *w = 46;
        *x0 = x - *w >= 0 ? x - *w : x;
    } else {
        *w = 40;
        *x0 = x + *w <= total ? x : x - *w;
    }
}

static int marker_at(App *a, double x, double y)
{
    int hit = MARK_NONE;
    double best = 1e9;

    for (int which = MARK_START; which <= MARK_END; which++) {
        double mx = marker_x(a, which), fx, fw, dist = fabs(x - mx);
        flag_span(a, which, &fx, &fw);
        int on_line = dist <= GRAB_PX;
        int on_flag = y >= FLAG_Y && y <= FLAG_Y + FLAG_H && x >= fx && x <= fx + fw;
        if (!on_line && !on_flag)
            continue;
        if (on_flag && !on_line)
            dist = GRAB_PX;
        /* When both lines are in reach, the side the pointer is on decides. */
        if (dist < best || (dist == best && x > mx)) {
            best = dist;
            hit = which;
        }
    }
    return hit;
}

/* ---- status ------------------------------------------------------------ */

static void update_status(App *a)
{
    char play[300], loop[160], seam_text[160], text[512];
    Seam seam;
    PlayerState state;
    long pos, passes, play_start;
    int pending;

    lock_audio(a);
    state = a->player.state;
    pos = a->player.pos;
    passes = a->player.passes;
    play_start = a->player.play_start;
    pending = player_loop_pending(&a->player);
    unlock_audio(a);

    if (!a->dev)
        snprintf(play, sizeof play, "No sound: %s", a->audio_err);
    else if (state != PLAYER_PLAYING)
        snprintf(play, sizeof play, "Stopped");
    else if (passes == 0 && pos < play_start)
        snprintf(play, sizeof play, "Playing: attack, before the loop");
    else
        snprintf(play, sizeof play, "Playing: loop, pass %ld", passes + 1);
    if (pending)
        g_strlcat(play, "; old points until this pass ends", sizeof play);

    if (a->selected)
        snprintf(text, sizeof text, "%s   ·   %s marker selected", play,
                 a->selected == MARK_START ? "Start" : "End");
    else
        snprintf(text, sizeof text, "%s", play);
    if (g_strcmp0(text, gtk_label_get_text(GTK_LABEL(a->status))) != 0)
        gtk_label_set_text(GTK_LABEL(a->status), text);

    loop_describe(loop, sizeof loop, a->loop_start, a->loop_end, a->sample.rate);
    seam_measure(&a->sample, a->loop_start, a->loop_end, &seam);
    seam_describe(seam_text, sizeof seam_text, &seam, a->sample.peak);
    snprintf(text, sizeof text, "%s   ·   %s", loop, seam_text);
    if (g_strcmp0(text, gtk_label_get_text(GTK_LABEL(a->loop_info))) != 0)
        gtk_label_set_text(GTK_LABEL(a->loop_info), text);
}

static void report_loop(App *a)
{
    if (a->loop_start == a->printed_start && a->loop_end == a->printed_end)
        return;
    a->printed_start = a->loop_start;
    a->printed_end = a->loop_end;
    printf("loop_start=%ld loop_end=%ld\n", a->loop_start, a->loop_end);
    fflush(stdout);
}

/* ---- drawing ----------------------------------------------------------- */

static void ensure_peaks(App *a)
{
    int cols = (int)wave_width(a);
    const Sample *s = &a->sample;

    if (cols == a->pk_cols)
        return;
    a->pk_min = g_realloc_n(a->pk_min, (gsize)cols, sizeof(float));
    a->pk_max = g_realloc_n(a->pk_max, (gsize)cols, sizeof(float));
    a->pk_cols = cols;
    for (int c = 0; c < cols; c++) {
        long f0 = (long)((double)c * (double)s->nframes / cols);
        long f1 = (long)((double)(c + 1) * (double)s->nframes / cols);
        if (f1 <= f0)
            f1 = f0 + 1;
        if (f1 > s->nframes)
            f1 = s->nframes;
        /* Reach back one frame so neighbouring columns join into one trace. */
        if (f0 > 0)
            f0--;
        float lo = s->mono[f0], hi = s->mono[f0];
        for (long f = f0 + 1; f < f1; f++) {
            if (s->mono[f] < lo)
                lo = s->mono[f];
            if (s->mono[f] > hi)
                hi = s->mono[f];
        }
        a->pk_min[c] = lo;
        a->pk_max[c] = hi;
    }
}

static void draw_text(App *a, cairo_t *cr, const char *text, double x, double y, double align)
{
    PangoLayout *layout = gtk_widget_create_pango_layout(a->area, text);
    PangoFontDescription *font = pango_font_description_from_string("Sans 9");
    int w, h;

    pango_layout_set_font_description(layout, font);
    pango_layout_get_pixel_size(layout, &w, &h);
    cairo_move_to(cr, x - align * w, y - h / 2.0);
    pango_cairo_show_layout(cr, layout);
    pango_font_description_free(font);
    g_object_unref(layout);
}

static void draw_ruler(App *a, cairo_t *cr, double height)
{
    double width = wave_width(a);
    double dur = (double)a->sample.nframes / a->sample.rate;
    double min_step = 80.0 * dur / width;
    double mag = pow(10, floor(log10(min_step)));
    double step = mag;
    static const double mult[] = {1, 2, 5, 10};

    for (size_t i = 0; i < G_N_ELEMENTS(mult); i++) {
        step = mag * mult[i];
        if (step >= min_step)
            break;
    }
    int decimals = step >= 1 ? 0 : (int)ceil(-log10(step) - 1e-9);
    double y = height - RULER_H;
    double total = gtk_widget_get_allocated_width(a->area);

    cairo_set_source_rgb(cr, 0.56, 0.59, 0.64);
    cairo_set_line_width(cr, 1);
    for (int i = 0; i * step <= dur + 1e-9; i++) {
        char label[32];
        double x = floor(PAD_X + i * step / dur * width) + 0.5;
        cairo_move_to(cr, x, y);
        cairo_line_to(cr, x, y + 5);
        cairo_stroke(cr);
        snprintf(label, sizeof label, "%.*f s", decimals, i * step);
        /* The last label would run off the window, so it sits left of its tick. */
        if (x + 48 > total)
            draw_text(a, cr, label, x - 4, y + 13, 1);
        else
            draw_text(a, cr, label, x + 4, y + 13, 0);
    }
}

static void draw_marker(App *a, cairo_t *cr, int which, double bottom)
{
    double x = marker_x(a, which), fx, fw;

    flag_span(a, which, &fx, &fw);
    if (which == MARK_START)
        cairo_set_source_rgb(cr, 0.37, 0.85, 0.56);
    else
        cairo_set_source_rgb(cr, 0.96, 0.65, 0.29);
    cairo_set_line_width(cr, which == a->selected ? 4 : 2);
    cairo_move_to(cr, x, FLAG_Y);
    cairo_line_to(cr, x, bottom);
    cairo_stroke(cr);
    cairo_rectangle(cr, fx, FLAG_Y, fw, FLAG_H);
    cairo_fill(cr);
    if (which == a->selected) {
        cairo_set_source_rgb(cr, 1, 1, 1);
        cairo_set_line_width(cr, 2);
        cairo_rectangle(cr, fx + 1, FLAG_Y + 1, fw - 2, FLAG_H - 2);
        cairo_stroke(cr);
    }
    cairo_set_source_rgb(cr, 0.07, 0.08, 0.09);
    draw_text(a, cr, which == MARK_START ? "start" : "end", fx + fw / 2, FLAG_Y + FLAG_H / 2, 0.5);
}

static gboolean on_draw(GtkWidget *widget, cairo_t *cr, gpointer data)
{
    App *a = data;
    double height = gtk_widget_get_allocated_height(widget);
    double top = WAVE_TOP, bottom = height - RULER_H;
    double mid = (top + bottom) / 2, amp = (bottom - top) / 2 * 0.92 / a->peak;
    double xs = marker_x(a, MARK_START), xe = marker_x(a, MARK_END);

    lock_audio(a);
    PlayerState state = a->player.state;
    long pos = a->player.pos;
    int pending = player_loop_pending(&a->player);
    long play_start = a->player.play_start, play_end = a->player.play_end;
    unlock_audio(a);

    /* The shading follows what is sounding; the markers follow the pointer. */
    if (pending) {
        xs = frame_to_x(a, play_start);
        xe = frame_to_x(a, play_end);
    }

    cairo_set_source_rgb(cr, 0.105, 0.115, 0.13);
    cairo_paint(cr);

    cairo_set_source_rgba(cr, 0.37, 0.85, 0.56, 0.13);
    cairo_rectangle(cr, xs, top, xe - xs, bottom - top);
    cairo_fill(cr);

    cairo_set_source_rgb(cr, 0.22, 0.24, 0.27);
    cairo_set_line_width(cr, 1);
    cairo_move_to(cr, PAD_X, floor(mid) + 0.5);
    cairo_line_to(cr, PAD_X + wave_width(a), floor(mid) + 0.5);
    cairo_stroke(cr);

    /* Lead-in, loop, and the tail that is never reached get their own shade. */
    ensure_peaks(a);
    int region = -1;
    for (int c = 0; c < a->pk_cols; c++) {
        double x = PAD_X + c + 0.5;
        int r = x < xs ? 0 : x < xe ? 1 : 2;
        if (r != region) {
            cairo_stroke(cr);
            region = r;
            if (r == 0)
                cairo_set_source_rgb(cr, 0.55, 0.72, 0.93);
            else if (r == 1)
                cairo_set_source_rgb(cr, 0.56, 0.93, 0.70);
            else
                cairo_set_source_rgb(cr, 0.34, 0.36, 0.40);
        }
        double y0 = mid - a->pk_max[c] * amp, y1 = mid - a->pk_min[c] * amp;
        if (y1 - y0 < 1) {
            y0 -= 0.5;
            y1 += 0.5;
        }
        cairo_move_to(cr, x, y0);
        cairo_line_to(cr, x, y1);
    }
    cairo_stroke(cr);

    draw_ruler(a, cr, height);
    draw_marker(a, cr, MARK_START, bottom);
    draw_marker(a, cr, MARK_END, bottom);

    if (pending) {
        static const double dash[] = {4, 4};
        cairo_set_source_rgb(cr, 0.56, 0.93, 0.70);
        cairo_set_line_width(cr, 1);
        cairo_set_dash(cr, dash, 2, 0);
        cairo_move_to(cr, floor(xs) + 0.5, top);
        cairo_line_to(cr, floor(xs) + 0.5, bottom);
        cairo_move_to(cr, floor(xe) + 0.5, top);
        cairo_line_to(cr, floor(xe) + 0.5, bottom);
        cairo_stroke(cr);
        cairo_set_dash(cr, NULL, 0, 0);
    }

    if (state != PLAYER_STOPPED) {
        double x = frame_to_x(a, pos);
        cairo_set_source_rgb(cr, 1, 1, 1);
        cairo_set_line_width(cr, 1.5);
        cairo_move_to(cr, x, top);
        cairo_line_to(cr, x, bottom);
        cairo_stroke(cr);
    }
    return FALSE;
}

/* ---- playback ---------------------------------------------------------- */

static gboolean on_tick(GtkWidget *widget, GdkFrameClock *clock, gpointer data)
{
    App *a = data;
    (void)clock;

    lock_audio(a);
    PlayerState state = a->player.state;
    unlock_audio(a);

    gtk_widget_queue_draw(widget);
    update_status(a);
    if (state == PLAYER_STOPPED) {
        SDL_PauseAudioDevice(a->dev, 1);
        a->tick_id = 0;
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

static void toggle_play(App *a)
{
    if (!a->dev)
        return;

    lock_audio(a);
    if (a->player.state == PLAYER_PLAYING)
        player_stop(&a->player);
    else
        player_start(&a->player);
    unlock_audio(a);

    SDL_PauseAudioDevice(a->dev, 0);
    if (!a->tick_id)
        a->tick_id = gtk_widget_add_tick_callback(a->area, on_tick, a, NULL);
    update_status(a);
}

/* ---- input ------------------------------------------------------------- */

static void marker_range(App *a, int which, long *lo, long *hi)
{
    if (which == MARK_START) {
        *lo = 0;
        *hi = a->loop_end - MIN_LOOP_FRAMES;
    } else {
        *lo = a->loop_start + MIN_LOOP_FRAMES;
        *hi = a->sample.nframes;
    }
}

static void set_marker(App *a, int which, long frame)
{
    if (which == MARK_START)
        a->loop_start = frame;
    else
        a->loop_end = frame;

    lock_audio(a);
    player_set_loop(&a->player, a->loop_start, a->loop_end);
    unlock_audio(a);
    update_status(a);
    gtk_widget_queue_draw(a->area);
}

static void move_marker(App *a, int which, long frame, gboolean snap)
{
    const Sample *s = &a->sample;
    long lo, hi, f;

    marker_range(a, which, &lo, &hi);
    /* Dragging to either end of the file means that end, not a crossing near it. */
    if (frame <= 0 || frame >= s->nframes || !snap)
        f = frame < lo ? lo : frame > hi ? hi : frame;
    else
        f = sample_snap(s, frame, lo, hi);
    set_marker(a, which, f);
}

/* Steps the selected marker to the neighbouring rising zero crossing, or by
 * one frame. It stays put when that would leave its range. */
static void nudge_selected(App *a, int dir, gboolean one_frame)
{
    long lo, hi, cur, f;

    marker_range(a, a->selected, &lo, &hi);
    cur = a->selected == MARK_START ? a->loop_start : a->loop_end;
    f = one_frame ? cur + dir : sample_step_crossing(&a->sample, cur, dir);
    if (f < lo || f > hi)
        return;
    set_marker(a, a->selected, f);
    report_loop(a);
}

static void set_cursor(App *a, gboolean resize)
{
    GdkWindow *win = gtk_widget_get_window(a->area);
    GdkCursor *cursor = NULL;

    if (!win)
        return;
    if (resize)
        cursor = gdk_cursor_new_from_name(gdk_window_get_display(win), "col-resize");
    gdk_window_set_cursor(win, cursor);
    if (cursor)
        g_object_unref(cursor);
}

static gboolean on_press(GtkWidget *widget, GdkEventButton *ev, gpointer data)
{
    App *a = data;
    (void)widget;

    if (ev->button != 1 || ev->type != GDK_BUTTON_PRESS)
        return FALSE;
    a->drag = a->selected = marker_at(a, ev->x, ev->y);
    a->drag_moved = FALSE;
    a->press_x = ev->x;
    update_status(a);
    gtk_widget_queue_draw(a->area);
    return TRUE;
}

static gboolean on_motion(GtkWidget *widget, GdkEventMotion *ev, gpointer data)
{
    App *a = data;
    (void)widget;

    if (!a->drag) {
        set_cursor(a, marker_at(a, ev->x, ev->y) != MARK_NONE);
        return TRUE;
    }
    /* A click that selects must not shift a marker placed to the frame. */
    if (!a->drag_moved && fabs(ev->x - a->press_x) < DRAG_START_PX)
        return TRUE;
    a->drag_moved = TRUE;
    move_marker(a, a->drag, x_to_frame(a, ev->x), (ev->state & GDK_SHIFT_MASK) != 0);
    return TRUE;
}

static gboolean on_release(GtkWidget *widget, GdkEventButton *ev, gpointer data)
{
    App *a = data;
    (void)widget;

    if (ev->button != 1 || !a->drag)
        return FALSE;
    a->drag = MARK_NONE;
    set_cursor(a, marker_at(a, ev->x, ev->y) != MARK_NONE);
    report_loop(a);
    return TRUE;
}

static gboolean on_key(GtkWidget *widget, GdkEventKey *ev, gpointer data)
{
    App *a = data;
    (void)widget;

    if (ev->keyval == GDK_KEY_space) {
        toggle_play(a);
        return TRUE;
    }
    if (a->selected && (ev->keyval == GDK_KEY_Left || ev->keyval == GDK_KEY_KP_Left ||
                        ev->keyval == GDK_KEY_Right || ev->keyval == GDK_KEY_KP_Right)) {
        int dir = ev->keyval == GDK_KEY_Left || ev->keyval == GDK_KEY_KP_Left ? -1 : 1;
        nudge_selected(a, dir, (ev->state & GDK_SHIFT_MASK) != 0);
        return TRUE;
    }
    if ((ev->state & GDK_CONTROL_MASK) && (ev->keyval == GDK_KEY_q || ev->keyval == GDK_KEY_w)) {
        gtk_widget_destroy(a->window);
        return TRUE;
    }
    return FALSE;
}

int main(int argc, char **argv)
{
    static App app;
    App *a = &app;
    char err[256];

    SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
    if (!gtk_init_check(&argc, &argv)) {
        fprintf(stderr, "sample-loop-bench: cannot open a display\n");
        return 1;
    }
    if (argc > 2) {
        fprintf(stderr, "usage: sample-loop-bench [file.wav]\n");
        return 2;
    }
    const char *path = argc == 2 ? argv[1] : "fixtures/reed.wav";
    if (sample_load_wav(&a->sample, path, err, sizeof err) < 0) {
        fprintf(stderr, "sample-loop-bench: %s: %s\n", path, err);
        return 1;
    }

    const Sample *s = &a->sample;
    a->peak = 0;
    for (long i = 0; i < s->nframes; i++)
        a->peak = fmaxf(a->peak, fabsf(s->mono[i]));
    if (a->peak <= 0)
        a->peak = 1;

    /* Start with the middle third, which sits in the held part of most notes. */
    a->loop_start = sample_snap(s, s->nframes / 3, 0, s->nframes - MIN_LOOP_FRAMES);
    a->loop_end = sample_snap(s, s->nframes * 2 / 3, a->loop_start + MIN_LOOP_FRAMES, s->nframes);
    a->printed_start = a->printed_end = -1;
    player_init(&a->player, s);
    player_set_loop(&a->player, a->loop_start, a->loop_end);
    open_audio(a);

    a->window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    char *base = g_path_get_basename(path);
    char *title = g_strdup_printf("%s - Sample Loop Bench", base);
    gtk_window_set_title(GTK_WINDOW(a->window), title);
    g_free(title);
    g_free(base);
    gtk_window_set_default_size(GTK_WINDOW(a->window), 1100, 420);
    g_signal_connect(a->window, "destroy", G_CALLBACK(gtk_main_quit), NULL);
    g_signal_connect(a->window, "key-press-event", G_CALLBACK(on_key), a);

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_container_add(GTK_CONTAINER(a->window), box);

    a->area = gtk_drawing_area_new();
    gtk_widget_set_size_request(a->area, 320, 160);
    gtk_widget_add_events(a->area, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK |
                                       GDK_POINTER_MOTION_MASK);
    g_signal_connect(a->area, "draw", G_CALLBACK(on_draw), a);
    g_signal_connect(a->area, "button-press-event", G_CALLBACK(on_press), a);
    g_signal_connect(a->area, "motion-notify-event", G_CALLBACK(on_motion), a);
    g_signal_connect(a->area, "button-release-event", G_CALLBACK(on_release), a);
    gtk_box_pack_start(GTK_BOX(box), a->area, TRUE, TRUE, 0);

    a->status = gtk_label_new("");
    a->loop_info = gtk_label_new("");
    GtkWidget *hint_play = gtk_label_new(
        "Space plays the attack once, then repeats the loop; Space again stops. "
        "Marker moves made while playing start at the next pass.");
    GtkWidget *hint_move = gtk_label_new(
        "Drag a marker to any frame (Shift: snap to the nearest rising zero crossing). "
        "Click it, then Left or Right steps one rising crossing (Shift: one frame).");
    GtkWidget *lines[] = {a->status, a->loop_info, hint_play, hint_move};
    for (size_t i = 0; i < G_N_ELEMENTS(lines); i++) {
        gtk_label_set_xalign(GTK_LABEL(lines[i]), 0);
        gtk_label_set_ellipsize(GTK_LABEL(lines[i]), PANGO_ELLIPSIZE_END);
        if (i >= 2)
            gtk_style_context_add_class(gtk_widget_get_style_context(lines[i]), "dim-label");
        g_object_set(lines[i], "margin-start", 6, "margin-end", 6, "margin-top", i == 0 ? 6 : 2,
                     "margin-bottom", i + 1 == G_N_ELEMENTS(lines) ? 6 : 0, NULL);
        gtk_box_pack_start(GTK_BOX(box), lines[i], FALSE, FALSE, 0);
    }

    update_status(a);
    report_loop(a);
    gtk_widget_show_all(a->window);
    gtk_main();

    if (a->dev)
        SDL_CloseAudioDevice(a->dev);
    SDL_Quit();
    g_free(a->pk_min);
    g_free(a->pk_max);
    sample_free(&a->sample);
    return 0;
}
