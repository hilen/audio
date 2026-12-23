#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#define STB_VORBIS_HEADER_ONLY
#include "stb_vorbis.h"
#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"
#undef STB_VORBIS_HEADER_ONLY
#include "stb_vorbis.h"
#undef L
#undef C
#undef R

typedef struct HaSource {
    ma_decoder decoder;
    void *encoded;
} HaSource;

static void ha_free(HaSource *s) {
    ma_decoder_uninit(&s->decoder);
    free(s->encoded);
    free(s);
}

static HaSource *ha_open(const char *path, const uint8_t *bytes, size_t count, int64_t rate, int64_t channels) {
    HaSource *s = calloc(1, sizeof(*s));
    if (!s) return NULL;
    ma_decoder_config cfg = ma_decoder_config_init(ma_format_s16, channels, rate);
    ma_result result = MA_INVALID_ARGS;
    if (*path) {
        result = ma_decoder_init_file(path, &cfg, &s->decoder);
    } else if (count && (s->encoded = malloc(count))) {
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

static void ha_drop(HaBlock *b) { free(b); }
static const uint8_t *ha_bytes(HaBlock *b, size_t *count) {
    *count = b->size;
    return b->data;
}

static HaBlock *ha_read(HaSource *s, int64_t frames) {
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

static bool ha_seek(HaSource *s, int64_t frame) {
    return frame >= 0 && ma_decoder_seek_to_pcm_frame(&s->decoder, frame) == MA_SUCCESS;
}
#define STB_VORBIS_HEADER_ONLY

typedef struct HaDevices {
    ma_context context;
    ma_device_info *list;
    ma_uint32 count;
} HaDevices;

static void ha_devices_free(HaDevices *d) {
    ma_context_uninit(&d->context);
    free(d);
}

static HaDevices *ha_devices(bool input) {
    HaDevices *d = calloc(1, sizeof(*d));
    if (!d) return NULL;
    ma_context_config cfg = ma_context_config_init();
    cfg.coreaudio.sessionCategory = input ? ma_ios_session_category_play_and_record : ma_ios_session_category_playback;
    if (ma_context_init(NULL, 0, &cfg, &d->context) != MA_SUCCESS) {
        free(d);
        return NULL;
    }
    ma_result result = input ? ma_context_get_devices(&d->context, NULL, NULL, &d->list, &d->count)
                             : ma_context_get_devices(&d->context, &d->list, &d->count, NULL, NULL);
    if (result == MA_SUCCESS) return d;
    ha_devices_free(d);
    return NULL;
}

static int64_t ha_count(HaDevices *d) { return d->count; }
static const char *ha_name(HaDevices *d, int64_t index) {
    return index >= 0 && index < d->count ? d->list[index].name : "";
}

static ma_device_id *ha_find(HaDevices *d, const char *name) {
    for (ma_uint32 i = 0; i < d->count; i++)
        if (!strcmp(name, d->list[i].name)) return &d->list[i].id;
    return NULL;
}

typedef struct HaMixer {
    ma_engine engine;
    HaDevices *devices;
    ma_uint32 refs;
    int rate, channels;
} HaMixer;

static void ha_release(HaMixer *m) {
    if (ma_atomic_fetch_sub_32(&m->refs, 1) != 1) return;
    ma_engine_uninit(&m->engine);
    if (m->devices) ha_devices_free(m->devices);
    free(m);
}

static HaMixer *ha_mixer(const char *name, int64_t rate, int64_t channels, bool offline) {
    HaMixer *m = calloc(1, sizeof(*m));
    if (!m) return NULL;
    m->refs = 1;
    ma_engine_config cfg = ma_engine_config_init();
    cfg.noDevice = offline;
    cfg.channels = m->channels = channels;
    cfg.sampleRate = m->rate = rate;
    if (!offline) {
        m->devices = ha_devices(false);
        if (!m->devices) goto fail;
        cfg.pContext = &m->devices->context;
        if (*name && !(cfg.pPlaybackDeviceID = ha_find(m->devices, name))) goto fail;
    }
    if (ma_engine_init(&cfg, &m->engine) == MA_SUCCESS) return m;
fail:
    if (m->devices) ha_devices_free(m->devices);
    free(m);
    return NULL;
}

static HaBlock *ha_render(HaMixer *m, int64_t frames) {
    if (m->devices) return NULL;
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

static void ha_voice_free(HaVoice *v) {
    ma_sound_uninit(&v->sound);
    if (v->source) ha_free(v->source);
    else ma_pcm_rb_uninit(&v->queue);
    ha_release(v->mixer);
    free(v);
}

static HaVoice *ha_play(HaMixer *m, const char *path, const uint8_t *bytes, size_t count, bool live) {
    HaVoice *v = calloc(1, sizeof(*v));
    if (!v) return NULL;
    ma_data_source *src;
    if (live) {
        if (ma_pcm_rb_init(ma_format_s16, m->channels, m->rate * 2, NULL, NULL, &v->queue) != MA_SUCCESS) goto fail;
        ma_pcm_rb_set_sample_rate(&v->queue, m->rate);
        src = &v->queue;
    } else {
        v->source = ha_open(path, bytes, count, m->rate, m->channels);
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

static bool ha_running(HaVoice *v) { return ma_sound_is_playing(&v->sound); }
static bool ha_pause(HaVoice *v, bool paused) {
    return (paused ? ma_sound_stop(&v->sound) : ma_sound_start(&v->sound)) == MA_SUCCESS;
}
static void ha_gain(HaVoice *v, double gain) { ma_sound_set_volume(&v->sound, (float)gain); }
static bool ha_jump(HaVoice *v, int64_t frame) {
    return v->source && frame >= 0 && ma_sound_seek_to_pcm_frame(&v->sound, frame) == MA_SUCCESS;
}
static int64_t ha_position(HaVoice *v) {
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

static int64_t ha_feed(HaVoice *v, const uint8_t *bytes, size_t count) {
    size_t stride = v->mixer->channels * 2;
    if (v->source || count % stride || count > UINT32_MAX) return -1;
    return ha_write(&v->queue, bytes, count / stride);
}

typedef struct HaInput {
    ma_device device;
    HaDevices *devices;
    ma_pcm_rb queue;
    ma_uint32 lost;
} HaInput;

static void ha_capture(ma_device *device, void *out, const void *input, ma_uint32 frames) {
    (void)out;
    HaInput *r = device->pUserData;
    ma_uint32 n = ha_write(&r->queue, input, frames);
    if (n < frames) ma_atomic_fetch_add_32(&r->lost, frames - n);
}

static void ha_close(HaInput *r) {
    if (r->devices) {
        ma_device_uninit(&r->device);
        ha_devices_free(r->devices);
    }
    ma_pcm_rb_uninit(&r->queue);
    free(r);
}

static HaInput *ha_record(const char *name, int64_t rate, int64_t channels) {
    HaInput *r = calloc(1, sizeof(*r));
    if (!r) return NULL;
    if (ma_pcm_rb_init(ma_format_s16, channels, rate * 2, NULL, NULL, &r->queue) != MA_SUCCESS) {
        free(r);
        return NULL;
    }
    r->devices = ha_devices(true);
    if (!r->devices) goto fail;
    ma_device_config cfg = ma_device_config_init(ma_device_type_capture);
    if (*name && !(cfg.capture.pDeviceID = ha_find(r->devices, name))) goto fail;
    cfg.sampleRate = rate;
    cfg.capture.channels = channels;
    cfg.capture.format = ma_format_s16;
    cfg.dataCallback = ha_capture;
    cfg.pUserData = r;
    if (ma_device_init(&r->devices->context, &cfg, &r->device) != MA_SUCCESS) goto fail;
    if (ma_device_start(&r->device) == MA_SUCCESS) return r;
    ma_device_uninit(&r->device);
fail:
    if (r->devices) ha_devices_free(r->devices);
    r->devices = NULL;
    ha_close(r);
    return NULL;
}

static int64_t ha_lost(HaInput *r) { return ma_atomic_load_32(&r->lost); }
static bool ha_stop(HaInput *r) { return ma_device_stop(&r->device) == MA_SUCCESS; }
static HaBlock *ha_receive(HaInput *r, int64_t limit) {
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
