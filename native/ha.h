#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#ifdef HA_BUILD
#include <ha_device.h>
#else
#include "../std/ha_device.h"
#endif

struct HaMixer;
struct HaSource;
struct HaBlock;
struct HaInput;
struct HaVoice;
#pragma GCC visibility push(default)
void ha_free(struct HaSource *s);
struct HaSource *ha_open(const uint8_t *bytes, size_t count, int64_t rate, int64_t channels);
void ha_drop(struct HaBlock *b);
const uint8_t *ha_bytes(struct HaBlock *b, size_t *count);
struct HaBlock *ha_read(struct HaSource *s, int64_t frames);
bool ha_seek(struct HaSource *s, int64_t frame);
void ha_release(struct HaMixer *m);
struct HaMixer *ha_mixer(const char *name, int64_t rate, int64_t channels, bool offline);
struct HaBlock *ha_render(struct HaMixer *m, int64_t frames);
void ha_voice_free(struct HaVoice *v);
struct HaVoice *ha_play(struct HaMixer *m, const uint8_t *bytes, size_t count, bool live);
bool ha_running(struct HaVoice *v);
bool ha_pause(struct HaVoice *v, bool paused);
void ha_gain(struct HaVoice *v, double gain);
bool ha_jump(struct HaVoice *v, int64_t frame);
int64_t ha_position(struct HaVoice *v);
int64_t ha_feed(struct HaVoice *v, const uint8_t *bytes, size_t count);
void ha_close(struct HaInput *r);
struct HaInput *ha_record(const char *name, int64_t rate, int64_t channels);
int64_t ha_lost(struct HaInput *r);
bool ha_stop(struct HaInput *r);
struct HaBlock *ha_receive(struct HaInput *r, int64_t limit);
#pragma GCC visibility pop
