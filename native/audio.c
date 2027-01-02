#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "ha.h"
#include <core.h>
#define STB_VORBIS_NO_STDIO
#define MA_DR_WAV_NO_STDIO
#define MA_DR_MP3_NO_STDIO
#define MA_DR_FLAC_NO_STDIO
#define MA_NO_RUNTIME_LINKING
#define MA_NO_DEVICE_IO
#define MA_NO_THREADING
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#define MA_NO_SSE2
#define MA_NO_AVX2
#define MA_NO_AVX512
#define MA_NO_NEON
#define MA_USE_STDINT
#define malloc hl_alloc
#define free hl_free
#define calloc hl_alloc_zero
#define realloc hl_resize
#include <math.h>
#define abs __builtin_abs
#define ldexp(x, n) ((x) * exp2((double)(n)))


static void ha_sort(void *base, size_t count, size_t size, int (*compare)(const void *, const void *)) {
    uint8_t *bytes = base;
    for (size_t gap = count / 2; gap; gap /= 2)
        for (size_t i = gap; i < count; ++i)
            for (size_t j = i; j >= gap; j -= gap) {
                uint8_t *a = bytes + (j-gap)*size;
                uint8_t *b = bytes + j*size;
                if (compare(a, b) <= 0) break;
                for (size_t k = 0; k < size; k++) {
                    uint8_t value = a[k];
                    a[k] = b[k];
                    b[k] = value;
                }
            }
}
#define qsort ha_sort

#define STB_VORBIS_HEADER_ONLY
#include "stb_vorbis.h"
#define MINIAUDIO_IMPLEMENTATION
#include <miniaudio.h>
#undef STB_VORBIS_HEADER_ONLY
#include "stb_vorbis.h"
#undef L
#undef C
#undef R

#pragma GCC visibility push(default)
typedef struct HaSource {
    ma_decoder decoder;
    void *encoded;
} HaSource;

void ha_free(HaSource *s) {
    ma_decoder_uninit(&s->decoder);
    free(s->encoded);
    free(s);
}

HaSource *ha_open(const uint8_t *bytes, size_t count, int64_t rate, int64_t channels) {
    HaSource *s = calloc(1, sizeof(*s));
    if (!s) return NULL;
    ma_decoder_config cfg = ma_decoder_config_init(ma_format_s16, channels, rate);
    ma_result result = MA_INVALID_ARGS;
    if (count && (s->encoded = malloc(count))) {
        memcpy(s->encoded, bytes, count);
        result = ma_decoder_init_memory(s->encoded, count, &cfg, &s->decoder);
    }
    if (result == MA_SUCCESS) return s;
    free(s->encoded);
    free(s);
    return NULL;
}

typedef struct HaBlock {
    size_t size;
    uint8_t data[];
} HaBlock;

static HaBlock *ha_block(int64_t frames, int channels) {
    if (frames < 1 || frames > 1048576) return NULL;
    size_t size = frames * channels * 2;
    HaBlock *b = malloc(sizeof(*b) + size);
    if (b) b->size = size;
    return b;
}

void ha_drop(HaBlock *b) { free(b); }
const uint8_t *ha_bytes(HaBlock *b, size_t *count) {
    *count = b->size;
    return b->data;
}

HaBlock *ha_read(HaSource *s, int64_t frames) {
    HaBlock *b = ha_block(frames, s->decoder.outputChannels);
    if (!b) return NULL;
    ma_uint64 n = 0;
    ma_result status = ma_decoder_read_pcm_frames(&s->decoder, b->data, frames, &n);
    if (status != MA_SUCCESS && status != MA_AT_END) {
        free(b);
        return NULL;
    }
    b->size = n * s->decoder.outputChannels * 2;
    return b;
}

bool ha_seek(HaSource *s, int64_t frame) {
    return frame >= 0 && ma_decoder_seek_to_pcm_frame(&s->decoder, frame) == MA_SUCCESS;
}

typedef struct HaMixer {
    ma_engine engine;
    void *device;
    ma_uint32 refs;
    int rate, channels;
} HaMixer;

static void ha_output(void *context, void *data, uint32_t frames) {
    HaMixer *m = context;
    ma_engine_read_pcm_frames(&m->engine, data, frames, NULL);
}

void ha_release(HaMixer *m) {
    if (ma_atomic_fetch_sub_32(&m->refs, 1) != 1) return;
    if (m->device) hl_audio_close(m->device);
    ma_engine_uninit(&m->engine);
    free(m);
}

HaMixer *ha_mixer(const char *name, int64_t rate, int64_t channels, bool offline) {
    HaMixer *m = calloc(1, sizeof(*m));
    if (!m) return NULL;
    m->refs = 1;
    ma_engine_config cfg = ma_engine_config_init();
    cfg.channels = m->channels = channels;
    cfg.sampleRate = m->rate = rate;
    if (ma_engine_init(&cfg, &m->engine) != MA_SUCCESS) {
        free(m);
        return NULL;
    }
    if (!offline) {
        m->device = hl_audio_open(name, rate, channels, false, m, ha_output);
        if (!m->device) {
            ha_release(m);
            return NULL;
        }
    }
    return m;
}

HaBlock *ha_render(HaMixer *m, int64_t frames) {
    if (m->device) return NULL;
    HaBlock *b = ha_block(frames, m->channels);
    if (!b) return NULL;
    float *out = calloc(frames * m->channels, sizeof(float));
    if (!out || ma_engine_read_pcm_frames(&m->engine, out, frames, NULL) != MA_SUCCESS) {
        free(b);
        free(out);
        return NULL;
    }
    ma_pcm_f32_to_s16(b->data, out, frames * m->channels, ma_dither_mode_none);
    free(out);
    return b;
}

typedef struct HaVoice {
    HaMixer *mixer;
    ma_sound sound;
    HaSource *source;
    ma_pcm_rb queue;
} HaVoice;

void ha_voice_free(HaVoice *v) {
    ma_sound_uninit(&v->sound);
    if (v->source) ha_free(v->source);
    else ma_pcm_rb_uninit(&v->queue);
    ha_release(v->mixer);
    free(v);
}

HaVoice *ha_play(HaMixer *m, const uint8_t *bytes, size_t count, bool live) {
    HaVoice *v = calloc(1, sizeof(*v));
    if (!v) return NULL;
    ma_data_source *src;
    if (live) {
        if (ma_pcm_rb_init(ma_format_s16, m->channels, m->rate * 2, NULL, NULL, &v->queue) != MA_SUCCESS) goto fail;
        ma_pcm_rb_set_sample_rate(&v->queue, m->rate);
        src = &v->queue;
    } else {
        v->source = ha_open(bytes, count, m->rate, m->channels);
        if (!v->source) goto fail;
        src = &v->source->decoder;
    }
    if (ma_sound_init_from_data_source(&m->engine, src, MA_SOUND_FLAG_NO_SPATIALIZATION, NULL, &v->sound) != MA_SUCCESS) {
        if (live) ma_pcm_rb_uninit(&v->queue);
        else ha_free(v->source);
        goto fail;
    }
    v->mixer = m;
    ma_atomic_fetch_add_32(&m->refs, 1);
    if (ma_sound_start(&v->sound) == MA_SUCCESS) return v;
    ha_voice_free(v);
    return NULL;
fail:
    free(v);
    return NULL;
}

bool ha_running(HaVoice *v) { return ma_sound_is_playing(&v->sound); }
bool ha_pause(HaVoice *v, bool paused) {
    return (paused ? ma_sound_stop(&v->sound) : ma_sound_start(&v->sound)) == MA_SUCCESS;
}
void ha_gain(HaVoice *v, double gain) { ma_sound_set_volume(&v->sound, (float)gain); }
bool ha_jump(HaVoice *v, int64_t frame) {
    return v->source && frame >= 0 && ma_sound_seek_to_pcm_frame(&v->sound, frame) == MA_SUCCESS;
}
int64_t ha_position(HaVoice *v) {
    ma_uint64 n;
    if (!v->source || ma_sound_get_cursor_in_pcm_frames(&v->sound, &n) != MA_SUCCESS) return -1;
    return n;
}

static ma_uint32 ha_write(ma_pcm_rb *rb, const uint8_t *bytes, ma_uint32 frames) {
    ma_uint32 written = 0;
    while (written < frames) {
        void *out;
        ma_uint32 n = frames - written;
        if (ma_pcm_rb_acquire_write(rb, &n, &out) != MA_SUCCESS || !n) break;
        memcpy(out, bytes + written * rb->channels * 2, n * rb->channels * 2);
        if (ma_pcm_rb_commit_write(rb, n) != MA_SUCCESS) break;
        written += n;
    }
    return written;
}

int64_t ha_feed(HaVoice *v, const uint8_t *bytes, size_t count) {
    size_t stride = v->mixer->channels * 2;
    if (v->source || count % stride || count > UINT32_MAX) return -1;
    return ha_write(&v->queue, bytes, count / stride);
}

typedef struct HaInput {
    void *device;
    ma_pcm_rb queue;
    ma_uint32 lost;
} HaInput;

static void ha_capture(void *context, void *input, uint32_t frames) {
    HaInput *r = context;
    uint32_t n = ha_write(&r->queue, input, frames);
    if (n < frames) ma_atomic_fetch_add_32(&r->lost, frames - n);
}

void ha_close(HaInput *r) {
    if (r->device) hl_audio_close(r->device);
    ma_pcm_rb_uninit(&r->queue);
    free(r);
}

HaInput *ha_record(const char *name, int64_t rate, int64_t channels) {
    HaInput *r = calloc(1, sizeof(*r));
    if (!r) return NULL;
    if (ma_pcm_rb_init(ma_format_s16, channels, rate * 2, NULL, NULL, &r->queue) != MA_SUCCESS) {
        free(r);
        return NULL;
    }
    r->device = hl_audio_open(name, rate, channels, true, r, ha_capture);
    if (r->device) return r;
    ha_close(r);
    return NULL;
}

int64_t ha_lost(HaInput *r) { return ma_atomic_load_32(&r->lost); }
bool ha_stop(HaInput *r) { return hl_audio_stop(r->device); }
HaBlock *ha_receive(HaInput *r, int64_t limit) {
    if (limit < 1) return NULL;
    ma_uint32 n = ma_pcm_rb_available_read(&r->queue);
    if (n > limit) n = limit;
    HaBlock *b = ha_block(n ? n : 1, r->queue.channels);
    if (!b) return NULL;
    if (!n) b->size = 0;
    else if (ma_data_source_read_pcm_frames(&r->queue, b->data, n, NULL) != MA_SUCCESS) {
        free(b);
        return NULL;
    }
    return b;
}
#pragma GCC visibility pop
