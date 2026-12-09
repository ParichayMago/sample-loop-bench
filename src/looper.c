#define SDL_MAIN_HANDLED
#include "looper.h"

#include <SDL.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FADE_SECONDS 0.005f

int sample_init(Sample *s, float *frames, long nframes, int channels, int rate)
{
    memset(s, 0, sizeof *s);
    s->frames = frames;
    s->nframes = nframes;
    s->channels = channels;
    s->rate = rate;
    s->mono = malloc(sizeof(float) * (size_t)(nframes > 0 ? nframes : 1));
    s->rising = malloc(sizeof(long) * (size_t)(nframes > 0 ? nframes : 1));
    if (!s->mono || !s->rising) {
        sample_free(s);
        return -1;
    }
    for (long i = 0; i < nframes; i++) {
        float sum = 0;
        for (int c = 0; c < channels; c++) {
            sum += frames[i * channels + c];
            s->peak = fmaxf(s->peak, fabsf(frames[i * channels + c]));
        }
        s->mono[i] = sum / (float)channels;
    }
    for (long i = 1; i < nframes; i++)
        if (s->mono[i - 1] < 0 && s->mono[i] >= 0)
            s->rising[s->nrising++] = i;
    return 0;
}

int sample_load_wav(Sample *s, const char *path, char *err, size_t errlen)
{
    SDL_AudioSpec spec;
    Uint8 *wav = NULL;
    Uint32 len = 0;
    SDL_AudioCVT cvt;

    memset(s, 0, sizeof *s);
    if (!SDL_LoadWAV(path, &spec, &wav, &len)) {
        snprintf(err, errlen, "%s", SDL_GetError());
        return -1;
    }
    int needed = SDL_BuildAudioCVT(&cvt, spec.format, spec.channels, spec.freq,
                                   AUDIO_F32SYS, spec.channels, spec.freq);
    if (needed < 0) {
        snprintf(err, errlen, "%s", SDL_GetError());
        SDL_FreeWAV(wav);
        return -1;
    }
    size_t cap = (size_t)len * (size_t)(needed ? cvt.len_mult : 1);
    Uint8 *buf = malloc(cap ? cap : 1);
    if (!buf) {
        snprintf(err, errlen, "out of memory");
        SDL_FreeWAV(wav);
        return -1;
    }
    memcpy(buf, wav, len);
    SDL_FreeWAV(wav);

    size_t bytes = len;
    if (needed) {
        cvt.buf = buf;
        cvt.len = (int)len;
        if (SDL_ConvertAudio(&cvt) < 0) {
            snprintf(err, errlen, "%s", SDL_GetError());
            free(buf);
            return -1;
        }
        bytes = (size_t)cvt.len_cvt;
    }
    long nframes = (long)(bytes / (sizeof(float) * spec.channels));
    if (nframes < MIN_LOOP_FRAMES) {
        snprintf(err, errlen, "too short to loop (%ld frames)", nframes);
        free(buf);
        return -1;
    }
    if (sample_init(s, (float *)buf, nframes, spec.channels, spec.freq) < 0) {
        snprintf(err, errlen, "out of memory");
        return -1;
    }
    return 0;
}

void sample_free(Sample *s)
{
    free(s->frames);
    free(s->mono);
    free(s->rising);
    memset(s, 0, sizeof *s);
}

static long clampl(long v, long lo, long hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

long sample_snap(const Sample *s, long frame, long lo, long hi)
{
    frame = clampl(frame, lo, hi);

    /* First crossing at or after `frame`. */
    long a = 0, b = s->nrising;
    while (a < b) {
        long m = a + (b - a) / 2;
        if (s->rising[m] < frame)
            a = m + 1;
        else
            b = m;
    }

    /* Beyond one cycle of a 20 Hz tone the marker would jump away from the
     * pointer, so leave it where it was put. */
    long best = -1, best_dist = s->rate / 20 + 1;
    for (long i = a - 1; i <= a; i++) {
        if (i < 0 || i >= s->nrising)
            continue;
        long z = s->rising[i];
        long dist = z > frame ? z - frame : frame - z;
        if (z >= lo && z <= hi && dist < best_dist) {
            best = z;
            best_dist = dist;
        }
    }
    return best >= 0 ? best : frame;
}

long sample_step_crossing(const Sample *s, long frame, int dir)
{
    /* First crossing after `frame`. */
    long a = 0, b = s->nrising;
    while (a < b) {
        long m = a + (b - a) / 2;
        if (s->rising[m] <= frame)
            a = m + 1;
        else
            b = m;
    }
    if (dir > 0)
        return a < s->nrising ? s->rising[a] : -1;
    a--;
    if (a >= 0 && s->rising[a] == frame)
        a--;
    return a >= 0 ? s->rising[a] : -1;
}

void seam_measure(const Sample *s, long start, long end, Seam *seam)
{
    int ch = s->channels;

    memset(seam, 0, sizeof *seam);
    for (int c = 0; c < ch; c++) {
        float last = s->frames[(end - 1) * ch + c];
        float first = s->frames[start * ch + c];
        float next = end < s->nframes ? s->frames[end * ch + c] : 0;
        if (c == 0 || fabsf(first - next) > fabsf(seam->step)) {
            seam->last = last;
            seam->first = first;
            seam->next = next;
            seam->step = first - next;
        }
    }
}

void seam_describe(char *buf, size_t len, const Seam *seam, float peak)
{
    long last = lroundf(seam->last * 32768.0f), first = lroundf(seam->first * 32768.0f);
    long next = lroundf(seam->next * 32768.0f);
    double percent = peak > 0 ? fabs((double)seam->step) / peak * 100.0 : 0;

    snprintf(buf, len, "Seam %+ld → %+ld (recording: %+ld), step %ld = %.1f%% of peak",
             last, first, next, labs(first - next), percent);
}

void player_init(Player *p, const Sample *s)
{
    memset(p, 0, sizeof *p);
    p->sample = s;
    p->loop_start = p->play_start = 0;
    p->loop_end = p->play_end = s->nframes;
    p->state = PLAYER_STOPPED;
}

void player_set_loop(Player *p, long start, long end)
{
    long n = p->sample->nframes;
    end = clampl(end, 1, n);
    start = clampl(start, 0, end - 1);
    p->loop_start = start;
    p->loop_end = end;
}

int player_loop_pending(const Player *p)
{
    return p->state == PLAYER_PLAYING &&
           (p->play_start != p->loop_start || p->play_end != p->loop_end);
}

void player_start(Player *p)
{
    p->play_start = p->loop_start;
    p->play_end = p->loop_end;
    p->pos = 0;
    p->passes = 0;
    p->gain = 1.0f;
    p->state = PLAYER_PLAYING;
}

void player_stop(Player *p)
{
    if (p->state == PLAYER_PLAYING)
        p->state = PLAYER_FADING;
}

void loop_describe(char *buf, size_t len, long start, long end, int rate)
{
    double r = rate;

    snprintf(buf, len, "Loop frames %ld to %ld (%.3f to %.3f s), length %ld frames = %.1f ms",
             start, end, (double)start / r, (double)end / r, end - start,
             (double)(end - start) * 1000.0 / r);
}

void player_render(Player *p, float *out, int nframes)
{
    const Sample *s = p->sample;
    int ch = s->channels;
    float fade_step = 1.0f / (FADE_SECONDS * (float)s->rate);

    for (int i = 0; i < nframes; i++) {
        if (p->state == PLAYER_STOPPED) {
            memset(out + (size_t)i * ch, 0, sizeof(float) * (size_t)(nframes - i) * ch);
            return;
        }
        if (p->pos >= p->play_end) {
            p->play_start = p->loop_start;
            p->play_end = p->loop_end;
            p->pos = p->play_start;
            p->passes++;
        }
        const float *in = s->frames + p->pos * ch;
        for (int c = 0; c < ch; c++)
            out[(size_t)i * ch + c] = in[c] * p->gain;
        p->pos++;

        if (p->state == PLAYER_FADING) {
            p->gain -= fade_step;
            if (p->gain <= 0) {
                p->gain = 0;
                p->state = PLAYER_STOPPED;
            }
        }
    }
}
