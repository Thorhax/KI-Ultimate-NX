// audio.h: sounds (16 bit PCM) and voices; times in seconds on the mixer's own clock
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
typedef struct { int16_t *pcm; int len, ch, rate, refs; } Sound;
extern long sound_bytes; void sound_count(Sound *s);
bool sound_decode(Sound *s, const uint8_t *b, size_t n); void sound_pitch(Sound *out, const Sound *s, double ratio); void sound_ref(Sound *s); void sound_unref(Sound *s);
void audio_init(void); void audio_exit(void); double audio_time(void); int audio_ended(int *ids, int max); int audio_voices(void);
int voice_play(Sound *s, double when, double offset, bool loop, double from, double to, double rate, float l, float r); void voice_gain(int id, float l, float r); void voice_stop(int id);
