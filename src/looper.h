#ifndef LOOPER_H
#define LOOPER_H

#include <stddef.h>

/* Shortest loop the markers can be dragged to, in frames. */
#define MIN_LOOP_FRAMES 16

typedef struct {
    float *frames;  /* interleaved, `channels` values per frame */
    float *mono;    /* channel average, used for drawing and snapping */
    long nframes;
    int channels;
    int rate;
    long *rising;   /* frames where the mono signal crosses zero going up */
    long nrising;
    float peak;     /* largest magnitude on any channel */
} Sample;

/* Takes ownership of `frames` (allocated with malloc). Returns 0 on success. */
int sample_init(Sample *s, float *frames, long nframes, int channels, int rate);
int sample_load_wav(Sample *s, const char *path, char *err, size_t errlen);
void sample_free(Sample *s);

/* Nearest rising zero crossing to `frame` inside [lo, hi]. Falls back to
 * `frame` clamped to [lo, hi] when no crossing is close enough to count. */
long sample_snap(const Sample *s, long frame, long lo, long hi);

/* The rising zero crossing after `frame` (dir > 0) or before it (dir < 0),
 * or -1 when there is none that way. */
long sample_step_crossing(const Sample *s, long frame, int dir);

/* What happens where the loop wraps from its last frame back to its first.
 * Values are in sample units (1.0 = full scale). */
typedef struct {
    float last;  /* final frame of the loop */
    float first; /* first frame of the loop, which follows `last` on each repeat */
    float next;  /* frame that followed `last` in the recording; 0 past the end */
    float step;  /* first - next: the jump the splice adds to the wave's own motion */
} Seam;

/* Measures the channel where the step is largest. */
void seam_measure(const Sample *s, long start, long end, Seam *seam);
/* For the status line, in 16-bit units, for example
 * "Seam -1390 → +1207 (recording: +1390), step 183 = 1.1% of peak". */
void seam_describe(char *buf, size_t len, const Seam *seam, float peak);

typedef enum { PLAYER_STOPPED, PLAYER_PLAYING, PLAYER_FADING } PlayerState;

typedef struct {
    const Sample *sample;
    long loop_start; /* requested loop: first frame */
    long loop_end;   /* requested loop: one past the last frame */
    long play_start; /* loop the pass now sounding runs on; it takes up the */
    long play_end;   /* requested loop each time it reaches play_end */
    long pos;        /* next frame to play */
    long passes;     /* times playback has jumped back to loop_start */
    PlayerState state;
    float gain;
} Player;

void player_init(Player *p, const Sample *s);
/* Clamps to 0 <= start < end <= nframes. While playing, the pass that is
 * sounding finishes on the points it began with, then start and end change
 * together; playback never returns to the lead-in. */
void player_set_loop(Player *p, long start, long end);
/* True while playing a pass that began before the last player_set_loop. */
int player_loop_pending(const Player *p);
/* Plays from the first frame of the sample, then repeats the loop. */
void player_start(Player *p);
/* Fades out over a few milliseconds, then stops. */
void player_stop(Player *p);
/* Writes `nframes` interleaved frames to `out`; silence when stopped. */
void player_render(Player *p, float *out, int nframes);

/* Loop points and length for the status line, for example
 * "Loop frames 5513 to 17663 (0.250 to 0.801 s), length 12150 frames = 551.0 ms". */
void loop_describe(char *buf, size_t len, long start, long end, int rate);

#endif
