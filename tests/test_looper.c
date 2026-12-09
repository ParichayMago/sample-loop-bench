#define SDL_MAIN_HANDLED
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "looper.h"

static int failures;

#define CHECK(cond)                                                      \
    do {                                                                 \
        if (!(cond)) {                                                   \
            fprintf(stderr, "%s:%d: failed: %s\n", __FILE__, __LINE__, #cond); \
            failures++;                                                  \
        }                                                                \
    } while (0)

/* A sample whose value at each frame is the frame number. */
static void ramp(Sample *s, long nframes, int channels)
{
    float *f = malloc(sizeof(float) * (size_t)(nframes * channels));
    for (long i = 0; i < nframes; i++)
        for (int c = 0; c < channels; c++)
            f[i * channels + c] = (float)i + (float)c * 0.5f;
    sample_init(s, f, nframes, channels, 1000);
}

static void test_attack_then_loop(void)
{
    Sample s;
    Player p;
    float out[45];

    ramp(&s, 100, 1);
    player_init(&p, &s);
    player_set_loop(&p, 10, 20);
    player_start(&p);
    player_render(&p, out, 45);

    /* Everything before the loop end plays once, attack included. */
    for (int i = 0; i < 20; i++)
        CHECK(out[i] == (float)i);
    /* After that only the loop repeats. */
    for (int i = 20; i < 45; i++)
        CHECK(out[i] == (float)(10 + (i - 20) % 10));
    CHECK(p.passes == 3);
    CHECK(p.state == PLAYER_PLAYING);
    sample_free(&s);
}

static void test_stereo(void)
{
    Sample s;
    Player p;
    float out[16];

    ramp(&s, 50, 2);
    player_init(&p, &s);
    player_set_loop(&p, 2, 5);
    player_start(&p);
    player_render(&p, out, 8);
    long want[8] = {0, 1, 2, 3, 4, 2, 3, 4};
    for (int i = 0; i < 8; i++) {
        CHECK(out[i * 2] == (float)want[i]);
        CHECK(out[i * 2 + 1] == (float)want[i] + 0.5f);
    }
    sample_free(&s);
}

static void test_loop_moved_while_playing(void)
{
    Sample s;
    Player p;
    float out[64];

    ramp(&s, 100, 1);
    player_init(&p, &s);
    player_set_loop(&p, 40, 60);
    player_start(&p);
    player_render(&p, out, 56);
    CHECK(p.pos == 56 && p.passes == 0);
    CHECK(!player_loop_pending(&p));

    /* The end marker lands behind the play position. The pass that is
     * sounding still runs to the end it started with... */
    player_set_loop(&p, 30, 50);
    CHECK(player_loop_pending(&p));
    CHECK(p.play_start == 40 && p.play_end == 60);
    player_render(&p, out, 4);
    for (int i = 0; i < 4; i++)
        CHECK(out[i] == (float)(56 + i));
    CHECK(player_loop_pending(&p));

    /* ...and the next one runs on the new start and end. */
    player_render(&p, out, 44);
    for (int i = 0; i < 44; i++)
        CHECK(out[i] == (float)(30 + i % 20));
    CHECK(p.passes == 3);
    CHECK(!player_loop_pending(&p));
    CHECK(p.play_start == 30 && p.play_end == 50);

    /* Start and end change together at the boundary, never one at a time,
     * and only the last request before the boundary counts. */
    player_set_loop(&p, 5, 50);
    player_set_loop(&p, 70, 80);
    player_render(&p, out, 36);
    for (int i = 0; i < 16; i++)
        CHECK(out[i] == (float)(34 + i));
    for (int i = 16; i < 36; i++)
        CHECK(out[i] == (float)(70 + (i - 16) % 10));

    /* Moving the points back to where they were leaves nothing pending. */
    player_set_loop(&p, 10, 20);
    CHECK(player_loop_pending(&p));
    player_set_loop(&p, 70, 80);
    CHECK(!player_loop_pending(&p));

    /* Out-of-range requests cannot run the player off the sample. */
    player_set_loop(&p, 500, -3);
    CHECK(p.loop_start >= 0 && p.loop_start < p.loop_end && p.loop_end <= 100);
    player_set_loop(&p, 90, 500);
    CHECK(p.loop_start == 90 && p.loop_end == 100);
    sample_free(&s);
}

static void test_loop_moved_during_attack(void)
{
    Sample s;
    Player p;
    float out[96];

    ramp(&s, 100, 1);
    player_init(&p, &s);
    player_set_loop(&p, 40, 60);
    player_start(&p);
    player_render(&p, out, 8);

    /* Moved before the loop was first reached: the attack is not replayed,
     * the first pass keeps its end, and the new points follow it. */
    player_set_loop(&p, 20, 30);
    player_render(&p, out + 8, 88);
    for (int i = 0; i < 60; i++)
        CHECK(out[i] == (float)i);
    for (int i = 60; i < 96; i++)
        CHECK(out[i] == (float)(20 + (i - 60) % 10));

    /* Points set while stopped apply from the first pass of the next start. */
    player_stop(&p);
    player_render(&p, out, 64);
    CHECK(p.state == PLAYER_STOPPED);
    player_set_loop(&p, 2, 6);
    CHECK(!player_loop_pending(&p));
    player_start(&p);
    player_render(&p, out, 10);
    long want[10] = {0, 1, 2, 3, 4, 5, 2, 3, 4, 5};
    for (int i = 0; i < 10; i++)
        CHECK(out[i] == (float)want[i]);
    sample_free(&s);
}

static void test_describe(void)
{
    char buf[160];

    loop_describe(buf, sizeof buf, 5513, 17663, 22050);
    CHECK(strcmp(buf, "Loop frames 5513 to 17663 (0.250 to 0.801 s), "
                      "length 12150 frames = 551.0 ms") == 0);
    loop_describe(buf, sizeof buf, 14738, 29363, 22050);
    CHECK(strstr(buf, "length 14625 frames = 663.3 ms") != NULL);
    loop_describe(buf, sizeof buf, 0, 48, 48000);
    CHECK(strstr(buf, "length 48 frames = 1.0 ms") != NULL);
}

static void test_stop_fades_out(void)
{
    Sample s;
    Player p;
    float out[64];

    ramp(&s, 100, 1);
    player_init(&p, &s);
    player_render(&p, out, 64);
    for (int i = 0; i < 64; i++)
        CHECK(out[i] == 0);

    player_set_loop(&p, 50, 100);
    player_start(&p);
    player_render(&p, out, 10);
    player_stop(&p);
    player_render(&p, out, 64);
    CHECK(p.state == PLAYER_STOPPED);
    CHECK(out[0] > 0);
    for (int i = 10; i < 64; i++)
        CHECK(out[i] == 0);

    /* Starting again plays from the top at full level. */
    player_start(&p);
    player_render(&p, out, 4);
    CHECK(out[1] == 1 && out[3] == 3);
    sample_free(&s);
}

static void test_snap(void)
{
    Sample s;
    long n = 1000;
    float *f = malloc(sizeof(float) * (size_t)n);

    /* 100-frame period, offset so rising crossings fall on 30, 130, 230, ... */
    for (long i = 0; i < n; i++)
        f[i] = sinf(2.0f * 3.14159265f * ((float)i - 29.5f) / 100.0f);
    sample_init(&s, f, n, 1, 2000);
    CHECK(s.nrising == 10);
    CHECK(s.rising[0] == 30 && s.rising[9] == 930);

    CHECK(sample_snap(&s, 135, 0, n) == 130);
    CHECK(sample_snap(&s, 185, 0, n) == 230);
    CHECK(sample_snap(&s, 30, 0, n) == 30);
    /* The nearest crossing is out of bounds, so the one inside wins. */
    CHECK(sample_snap(&s, 185, 0, 229) == 130);
    CHECK(sample_snap(&s, 175, 131, n) == 230);
    /* No crossing in bounds: stay put, clamped. */
    CHECK(sample_snap(&s, 150, 140, 160) == 150);
    CHECK(sample_snap(&s, 500, 140, 160) == 160);

    /* Arrow-key steps: the neighbouring crossing, from on or off a crossing. */
    CHECK(sample_step_crossing(&s, 130, 1) == 230);
    CHECK(sample_step_crossing(&s, 130, -1) == 30);
    CHECK(sample_step_crossing(&s, 135, 1) == 230);
    CHECK(sample_step_crossing(&s, 135, -1) == 130);
    CHECK(sample_step_crossing(&s, 0, 1) == 30);
    CHECK(sample_step_crossing(&s, 999, -1) == 930);
    CHECK(sample_step_crossing(&s, 30, -1) == -1);
    CHECK(sample_step_crossing(&s, 930, 1) == -1);
    sample_free(&s);

    /* A crossing a long way off does not pull the marker to it. */
    f = calloc((size_t)n, sizeof(float));
    f[0] = -1;
    f[1] = 1;
    for (long i = 2; i < n; i++)
        f[i] = 1;
    sample_init(&s, f, n, 1, 1000);
    CHECK(s.nrising == 1);
    CHECK(sample_snap(&s, 40, 0, n) == 1);
    CHECK(sample_snap(&s, 600, 0, n) == 600);
    sample_free(&s);
}

static void test_seam(void)
{
    Sample s;
    Seam seam;
    char buf[160];

    /* Frame i holds i/100, so wrapping from 59 back to 40 lands 0.2 below
     * the 0.6 that the recording had next. */
    float *f = malloc(sizeof(float) * 100);
    for (int i = 0; i < 100; i++)
        f[i] = (float)i / 100.0f;
    sample_init(&s, f, 100, 1, 1000);
    CHECK(fabsf(s.peak - 0.99f) < 1e-6f);
    seam_measure(&s, 40, 60, &seam);
    CHECK(seam.last == f[59] && seam.first == f[40] && seam.next == f[60]);
    CHECK(fabsf(seam.step + 0.2f) < 1e-6f);
    /* Nothing follows the last frame of the file, so silence stands in. */
    seam_measure(&s, 40, 100, &seam);
    CHECK(seam.last == f[99] && seam.next == 0 && seam.step == f[40]);
    /* The same content joins with no step at all. */
    seam_measure(&s, 60, 60, &seam);
    CHECK(seam.step == 0);
    sample_free(&s);

    /* With several channels, the one with the larger step is reported. */
    f = malloc(sizeof(float) * 200);
    for (int i = 0; i < 100; i++) {
        f[i * 2] = 0.25f;
        f[i * 2 + 1] = -(float)i / 100.0f;
    }
    sample_init(&s, f, 100, 2, 1000);
    seam_measure(&s, 10, 50, &seam);
    CHECK(seam.last == f[49 * 2 + 1] && seam.first == f[10 * 2 + 1] && seam.next == f[50 * 2 + 1]);
    CHECK(fabsf(seam.step - 0.4f) < 1e-6f);
    sample_free(&s);

    seam.last = -1390 / 32768.0f;
    seam.first = 1207 / 32768.0f;
    seam.next = 1390 / 32768.0f;
    seam.step = seam.first - seam.next;
    seam_describe(buf, sizeof buf, &seam, 16741 / 32768.0f);
    CHECK(strcmp(buf, "Seam -1390 → +1207 (recording: +1390), step 183 = 1.1% of peak") == 0);
}

static void test_load_fixture(const char *path)
{
    Sample s;
    char err[256] = "";

    CHECK(sample_load_wav(&s, path, err, sizeof err) == 0);
    if (err[0]) {
        fprintf(stderr, "%s: %s\n", path, err);
        return;
    }
    CHECK(s.channels == 1);
    CHECK(s.rate == 22050);
    CHECK(s.nframes == 44100);
    CHECK(s.nrising > 300);
    float peak = 0;
    for (long i = 0; i < s.nframes; i++)
        peak = fmaxf(peak, fabsf(s.mono[i]));
    CHECK(peak > 0.4f && peak <= 1.0f);
    CHECK(s.peak == peak);

    /* The middle-third loop the window opens with. */
    Seam seam;
    char buf[160];
    long start = sample_snap(&s, s.nframes / 3, 0, s.nframes - MIN_LOOP_FRAMES);
    long end = sample_snap(&s, s.nframes * 2 / 3, start + MIN_LOOP_FRAMES, s.nframes);
    CHECK(start == 14738 && end == 29363);
    seam_measure(&s, start, end, &seam);
    seam_describe(buf, sizeof buf, &seam, s.peak);
    CHECK(strcmp(buf, "Seam -1390 → +1207 (recording: +1390), step 183 = 1.1% of peak") == 0);
    CHECK(sample_step_crossing(&s, end, 1) == 29475);
    CHECK(sample_step_crossing(&s, end, -1) == 29250);
    sample_free(&s);

    CHECK(sample_load_wav(&s, "fixtures/missing.wav", err, sizeof err) < 0);
    CHECK(err[0] != 0);
}

int main(int argc, char **argv)
{
    test_attack_then_loop();
    test_stereo();
    test_loop_moved_while_playing();
    test_loop_moved_during_attack();
    test_describe();
    test_stop_fades_out();
    test_snap();
    test_seam();
    test_load_fixture(argc > 1 ? argv[1] : "fixtures/reed.wav");
    if (failures) {
        fprintf(stderr, "%d check(s) failed\n", failures);
        return 1;
    }
    printf("looper: all checks passed\n");
    return 0;
}
