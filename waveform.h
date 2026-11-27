#pragma once

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

enum waveform_channel { WAVEFORM_AVERAGE, WAVEFORM_LEFT, WAVEFORM_RIGHT };

// Mono history uses absolute audio-frame indices, including initial silence at negative indices.
// Storage compaction must not change the presentation cursor or trigger identity.
struct waveform_history {
    double *samples, *trace;
    int length, capacity, keep, window, rate, lookback, warmup, delay, frame, max_delay;
    int64_t first, end, last_time, left_trigger, right_trigger;
    double cursor, gain_cursor;
    int running, started;
    double *min, *max;
};

static inline int waveform_init(struct waveform_history *h, int rate, int duration_ms, int bars,
                                int block_frames, int framerate, int sync) {
    h->rate = rate;
    h->window = (int64_t)rate * duration_ms / 1000;

    if (h->window < 1)
        h->window = 1;

    // Allow a full 20 Hz cycle on either side of the displayed time, including rounding.
    h->lookback = sync ? (rate + 19) / 20 + 1 : 0;
    h->warmup = sync ? 100 + rate / 500 : 0;
    h->frame = (rate + framerate - 1) / framerate;

    // Two visual frames, or one input block plus a frame, whichever is longer. The extra frame
    // keeps the cursor from reaching the end of the data just before the next block arrives.
    h->delay = block_frames + h->frame;
    if (h->delay < 2 * h->frame)
        h->delay = 2 * h->frame;

    // The delay can grow later to fit larger blocks, so the history is sized for that.
    // Right after a block arrives the cursor can trail the end by up to twice the delay.
    h->max_delay = h->delay > rate / 4 ? h->delay : rate / 4;
    h->keep = h->window + 2 * h->lookback + h->warmup + 2 * h->max_delay + rate / 10;
    h->capacity = 2 * h->keep;
    h->length = h->keep;
    h->first = -h->keep;
    h->cursor = -h->delay;
    h->gain_cursor = h->cursor;
    h->left_trigger = h->right_trigger = INT64_MIN;
    h->trace = sync ? malloc(h->window * sizeof(double)) : NULL;
    h->samples = calloc(h->capacity, sizeof(double));
    h->min = calloc(bars, sizeof(double));
    h->max = calloc(bars, sizeof(double));

    return h->samples && h->min && h->max && (!sync || h->trace);
}

static inline void waveform_free(struct waveform_history *h) {
    free(h->samples);
    free(h->trace);
    free(h->min);
    free(h->max);
    memset(h, 0, sizeof(*h));
}

static inline void waveform_push(struct waveform_history *h, const double *in, int frames,
                                 int channels, enum waveform_channel mono) {
    if (frames <= 0)
        return;

    h->end += frames;
    if (frames > h->keep) {
        in += (int64_t)(frames - h->keep) * channels;
        frames = h->keep;
        h->length = 0; // The discarded prefix is a gap, not contiguous with the old history.
    }

    if (h->length + frames > h->capacity) {
        int retain = h->keep - frames;
        memmove(h->samples, h->samples + h->length - retain, retain * sizeof(double));
        h->length = retain;
    }

    for (int f = 0; f < frames; f++) {
        double sample = in[f * channels];
        if (channels == 2) {
            if (mono == WAVEFORM_AVERAGE)
                sample = (in[f * 2] + in[f * 2 + 1]) / 2;
            else if (mono == WAVEFORM_RIGHT)
                sample = in[f * 2 + 1];
        }

        h->samples[h->length++] = sample / 32768;
    }

    h->first = h->end - h->length;
}

static inline void waveform_discontinuity(struct waveform_history *h, int bars) {
    memset(h->samples, 0, h->capacity * sizeof(double));
    memset(h->min, 0, bars * sizeof(double));
    memset(h->max, 0, bars * sizeof(double));
    h->length = h->keep;
    h->first = h->end - h->keep;
    h->cursor = h->end - h->delay;
    h->started = h->running = 0;
    h->left_trigger = h->right_trigger = INT64_MIN;
    h->gain_cursor = h->cursor;
}

// Some backends negotiate a larger quantum than the requested block size. Increase the
// buffering delay by holding briefly, never by moving the presentation cursor backwards.
static inline void waveform_buffer(struct waveform_history *h, int block_frames) {
    int need = block_frames + h->frame;
    if (need > h->max_delay)
        need = h->max_delay;

    if (need > h->delay) {
        h->delay = need;
        h->running = 0;
    }
}

// Advance by elapsed monotonic time, not by how many samples arrived in this draw.
static inline void waveform_advance(struct waveform_history *h, int64_t now) {
    double elapsed = h->started ? (now - h->last_time) / 1000000000.0 : 0.0;
    h->last_time = now;
    if (!h->started) {
        if (!h->end)
            return;
        h->started = h->running = 1;
        h->cursor = h->end - h->delay;
        h->gain_cursor = h->cursor;
        return;
    }

    // A long render stall or dropped history gets a single bounded-latency resynchronization.
    int lag = h->delay + h->rate / 10;
    if (lag < 2 * h->delay)
        lag = 2 * h->delay;

    if (h->cursor - h->window - 2 * h->lookback - h->warmup < h->first ||
        h->end - h->cursor > lag) {
        h->cursor = h->end - h->delay;
        h->running = 1;
        h->gain_cursor = h->cursor;
        return;
    }

    if (!h->running) {
        if (h->end - h->cursor >= h->delay)
            h->running = 1;
        return; // Refill without replaying the time spent waiting for input.
    }

    double next = h->cursor + fmax(0.0, elapsed) * h->rate;
    if (next > h->end) {
        h->cursor = h->end;
        h->running = 0;
    } else {
        h->cursor = next;
    }
}

// Signed, gain-independent shape match. Stratify up to 128 samples with golden-ratio
// offsets so harmonic tones neither land on periodic zero crossings nor alias coherently.
static inline double waveform_match(const double *a, const double *b, int length) {
    double dot = 0.0, aa = 0.0, bb = 0.0;
    int count = length < 128 ? length : 128;
    for (int k = 0; k < count; k++) {
        int i = k;
        if (length > 128) {
            int base = (int)((int64_t)k * length / 128);
            int next = (int)((int64_t)(k + 1) * length / 128);
            uint32_t frac = (uint32_t)(k + 1) * 2654435761U;
            i = base + (int)(((uint64_t)frac * (uint32_t)(next - base)) >> 32);
        }
        dot += a[i] * b[i];
        aa += a[i] * a[i];
        bb += b[i] * b[i];
    }

    // The fixed sample positions can miss every pulse in a sparse periodic signal.
    if (count < length && (!aa || !bb)) {
        dot = aa = bb = 0.0;
        for (int i = 0; i < length; i++) {
            dot += a[i] * b[i];
            aa += a[i] * a[i];
            bb += b[i] * b[i];
        }
    }
    return aa && bb ? dot / sqrt(aa * bb) : 0.0;
}

static inline double waveform_score(const struct waveform_history *h, int ref, int edge,
                                    int distance) {
    double match = 1.0;
    if (ref >= 0 && ref != edge)
        match = waveform_match(h->samples + ref, h->samples + edge, h->window);
    return match < 0.5 ? -1.0 : match - 0.25 * distance / h->lookback;
}

// Find a matching rising crossing in [lo, hi]. For a left endpoint, also score the
// known crossing just before lo so a nearer but weaker match cannot displace it.
static inline int waveform_trigger(const struct waveform_history *h, int lo, int hi, int ref,
                                   int prefer_latest, int trigger) {
    if (lo > hi)
        return trigger;

    const double *in = h->samples;
    int from = lo > h->warmup ? lo - h->warmup : 0;
    // The filtered crossing can lag the raw edge. Only inspect already presented samples.
    int end = (int)((int64_t)floor(h->cursor) - h->first);
    if (end - hi > h->warmup)
        end = hi + h->warmup;
    double alpha = 2400.0 / (2400.0 + h->rate);
    double y = 0.0, peak = 0.0;
    for (int f = from; f < end; f++) {
        y += alpha * (in[f] - y);
        if (fabs(y) > peak)
            peak = fabs(y);
    }

    y = 0.0;
    int armed = 0, last_negative = -1;
    double best_score = trigger < 0 ? -1.0 : waveform_score(h, ref, trigger, hi - trigger);
    for (int f = from; f < end; f++) {
        y += alpha * (in[f] - y);

        if (y < -0.1 * peak && !armed) {
            armed = 1;
            last_negative = -1;
        }

        if (!armed)
            continue;

        if (y < 0.0) {
            if (in[f] < 0.0)
                last_negative = f;
        } else {
            int edge = (in[f] < 0.0 || last_negative < 0) ? f : last_negative + 1;
            armed = 0;
            if (edge < lo || edge > hi)
                continue;
            int distance = prefer_latest ? hi - edge : edge - lo;
            double score = waveform_score(h, ref, edge, distance);
            if (score > best_score) {
                trigger = edge;
                best_score = score;
            }
        }
    }

    return trigger;
}

// Present one search interval behind the latest complete window. Interpolate between
// complete, phase-aligned sweeps instead of holding a frame until the next bass cycle.
static inline const double *waveform_view(struct waveform_history *h) {
    int64_t time = (int64_t)floor(h->cursor) - h->window - h->lookback;
    int target = (int)(time - h->first);
    if (!h->trace)
        return h->samples + target;

    if (h->left_trigger < h->first || time < h->left_trigger || time >= h->right_trigger) {
        int lo = target - h->lookback;
        // After a cursor jump, an old sweep can still identify the right phase even
        // when it is too far behind to serve as an interpolation endpoint.
        int ref = -1;
        if (h->right_trigger >= h->first && h->right_trigger <= time)
            ref = (int)(h->right_trigger - h->first);
        int left = ref >= lo ? ref : -1;
        left = waveform_trigger(h, left >= 0 ? left + 1 : lo, target, ref, 1, left);
        int right =
            left < 0 ? -1 : waveform_trigger(h, target + 1, left + h->lookback, left, 0, -1);
        if (right < 0 && ref >= 0) {
            // A new note may already have its own pair. Try it before showing a rolling frame.
            int fresh = waveform_trigger(h, lo, target, -1, 1, -1);
            if (fresh >= 0 && fresh != left) {
                left = fresh;
                right = waveform_trigger(h, target + 1, left + h->lookback, left, 0, -1);
            }
        }
        if (right < 0) {
            h->left_trigger = h->right_trigger = INT64_MIN;
            return h->samples + target; // No matching pair: free-run at the same latency.
        }
        left = waveform_trigger(h, left + 1, target, right, 1, left);
        h->left_trigger = h->first + left;
        h->right_trigger = h->first + right;
    }

    const double *a = h->samples + (h->left_trigger - h->first);
    const double *b = h->samples + (h->right_trigger - h->first);
    double mix = (double)(time - h->left_trigger) / (h->right_trigger - h->left_trigger);
    for (int i = 0; i < h->window; i++)
        h->trace[i] = a[i] + mix * (b[i] - a[i]);
    return h->trace;
}

static inline double waveform_envelope(struct waveform_history *h, const double *window, int bars,
                                       double sens) {
    double peak = 0.0;
    for (int b = 0; b < bars; b++) {
        int start = (int64_t)b * h->window / bars;
        int end = (int64_t)(b + 1) * h->window / bars;
        if (end <= start)
            end = start + 1;

        int from = start > 0 ? start - 1 : 0;
        int to = end + 1 < h->window ? end + 1 : h->window;
        double min = window[from], max = window[from];
        for (int f = from + 1; f < to; f++) {
            if (window[f] < min)
                min = window[f];
            else if (window[f] > max)
                max = window[f];
        }

        min *= sens;
        max *= sens;
        peak = fmax(peak, fmax(fabs(min), fabs(max)));
        h->min[b] = fmax(-1.0, fmin(1.0, min));
        h->max[b] = fmax(-1.0, fmin(1.0, max));
    }

    return peak;
}

// snap the span [low, high] to whole pixels. all values are in pixels from the bottom and zero is
// the pixel border that is silence. the edges are rounded by their distance to zero so mirrored
// spans stay mirrored, with ties going away from zero. a span thinner than a pixel becomes the
// pixel it's centered in.
static inline void waveform_snap(double low, double high, double zero, int height, int *bottom,
                                 int *top) {
    double a, b;

    if (high - low < 1.0) {
        double distance = (low + high) / 2 - zero;
        double pixel = zero + (distance > 0 ? floor(distance) : -1 - floor(-distance));
        pixel = fmax(0.0, fmin(pixel, height - 1.0));
        a = pixel;
        b = fmin(pixel + 1.0, height);
    } else {
        a = fmax(0.0, fmin(zero + round(low - zero), height));
        b = fmax(0.0, fmin(zero + round(high - zero), height));
    }

    *bottom = a;
    *top = b;
}

// turn the envelope into [base, top] bar ranges, drawn as a line around the center. `total` is
// the full range of the output and `pixel` the size of the smallest step it can draw, both in
// output units. an even number of pixels is used so the center falls on a pixel border.
static inline void waveform_ranges(const struct waveform_history *h, int bars, double total,
                                   int pixel, float *top, int *base) {
    int half = total / pixel / 2;

    for (int n = 0; n < bars; n++) {
        int bottom, upper;
        waveform_snap(half + h->min[n] * half, half + h->max[n] * half, half, 2 * half, &bottom,
                      &upper);

        base[n] = bottom * pixel;
        top[n] = upper * pixel;
    }
}

// Preserve the old 60 FPS gain rates, expressed per second of presented audio.
static inline double waveform_gain(double peak, double seconds, int *initial) {
    if (peak > 1.0) {
        *initial = 0;
        return pow(0.98, seconds * 60.0);
    }

    if (peak > 0.0)
        return pow(1.001 * (*initial ? 1.1 : 1.0), seconds * 60.0);

    return 1.0;
}
