#include "nx_ssdx.h"

#include "nx_sdl.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "stb/stb_vorbis.c"

#include <s3/internal/audio.h>

/*
 * Software mixer. SDL2 on Switch exposes a single output device and has no per-voice streams, so
 * every playing sample (and the CD-audio track) is a "voice" that the device callback sums into
 * one 48 kHz stereo S16 stream.
 */

#define NX_OUTPUT_RATE 48000
#define NX_OUTPUT_SAMPLES 1024
#define NX_MAX_VOICES 64

static const int gS3_audio_max_volume = 255;

int PDS3StopSampleChannel(tS3_channel* pChannel);
int PDS3UpdateChannelVolume(tS3_channel* pChannel);
int PDS3UpdateChannelFrequency(tS3_channel* pChannel);
int PDS3IsCDAPlaying(void);
int PDS3InitCDA(void);
void PDS3UpdateCDAVolume(tS3_channel* pChannel, int pVolume);

typedef struct {
    Uint8* data;
    Uint32 size;
    int freq;
    int channels;
    int bits; /* 8 (unsigned) or 16 (signed) */
} tS3_audio_sample;

typedef struct {
    const Uint8* data; /* not owned: points into a sample, or at owned_data */
    Uint8* owned_data;
    Uint32 frames;
    int channels;
    int bits;
    double position; /* in source frames */
    double step;     /* source frames per output frame */
    int gain;        /* 0..256 */
    int pan_left;    /* 0..256 */
    int pan_right;   /* 0..256 */
    int looping;
    volatile int playing;
    int pan;
} tS3_audio_voice;

static SDL_AudioDeviceID gDevice;
static tS3_audio_voice* gVoices[NX_MAX_VOICES];
static int gVoice_count;
static tS3_audio_voice gCDA_voice;
static int gCDA_paused;

static void NXMixVoice(tS3_audio_voice* voice, Sint32* mix, int frames) {
    int i;

    for (i = 0; i < frames && voice->playing; i++) {
        Uint32 index = (Uint32)voice->position;
        int left;
        int right;

        if (index >= voice->frames) {
            if (!voice->looping) {
                voice->playing = 0;
                break;
            }
            voice->position -= (double)voice->frames;
            index = (Uint32)voice->position;
            if (index >= voice->frames) {
                voice->playing = 0;
                break;
            }
        }
        if (voice->bits == 16) {
            const Sint16* src = (const Sint16*)voice->data + (size_t)index * voice->channels;

            left = src[0];
            right = voice->channels > 1 ? src[1] : src[0];
        } else {
            const Uint8* src = voice->data + (size_t)index * voice->channels;

            left = ((int)src[0] - 128) << 8;
            right = voice->channels > 1 ? (((int)src[1] - 128) << 8) : left;
        }
        mix[i * 2] += ((left * voice->gain) >> 8) * voice->pan_left >> 8;
        mix[i * 2 + 1] += ((right * voice->gain) >> 8) * voice->pan_right >> 8;
        voice->position += voice->step;
    }
}

static void NXAudioCallback(void* userdata, Uint8* stream, int len) {
    Sint32 mix[NX_OUTPUT_SAMPLES * 2];
    Sint16* out = (Sint16*)stream;
    int total_frames = len / (int)(sizeof(Sint16) * 2);

    (void)userdata;
    while (total_frames > 0) {
        int frames = total_frames < NX_OUTPUT_SAMPLES ? total_frames : NX_OUTPUT_SAMPLES;
        int i;

        memset(mix, 0, sizeof(Sint32) * 2 * frames);
        for (i = 0; i < gVoice_count; i++) {
            if (gVoices[i]->playing) {
                NXMixVoice(gVoices[i], mix, frames);
            }
        }
        if (gCDA_voice.playing) {
            NXMixVoice(&gCDA_voice, mix, frames);
        }
        /* summed voices can exceed 16 bits: clamp instead of letting the cast wrap (crackle) */
        for (i = 0; i < frames * 2; i++) {
            Sint32 v = mix[i];

            if (v > 32767) {
                v = 32767;
            } else if (v < -32768) {
                v = -32768;
            }
            *out++ = (Sint16)v;
        }
        total_frames -= frames;
    }
}

static void NXLock(void) {
    if (gDevice != 0) {
        SDL_LockAudioDevice(gDevice);
    }
}

static void NXUnlock(void) {
    if (gDevice != 0) {
        SDL_UnlockAudioDevice(gDevice);
    }
}

static void NXSetPan(tS3_audio_voice* voice, int pan) {
    /* pan is in DirectSound units (-9999..9999); attenuate the far side linearly */
    voice->pan = pan;
    voice->pan_left = pan > 0 ? 256 - 256 * pan / 9999 : 256;
    voice->pan_right = pan < 0 ? 256 + 256 * pan / 9999 : 256;
}

static tS3_audio_voice* PDS3_GetVoice(tS3_channel* pChannel) {
    tS3_audio_voice* voice;

    if (pChannel == NULL) {
        return NULL;
    }
    voice = (tS3_audio_voice*)pChannel->type_struct_sample;
    if (voice == NULL) {
        if (gVoice_count >= NX_MAX_VOICES) {
            return NULL;
        }
        voice = (tS3_audio_voice*)malloc(sizeof(tS3_audio_voice));
        if (voice == NULL) {
            return NULL;
        }
        memset(voice, 0, sizeof(*voice));
        voice->gain = 256;
        NXSetPan(voice, 0);
        pChannel->type_struct_sample = (char*)voice;
        NXLock();
        gVoices[gVoice_count++] = voice;
        NXUnlock();
    }
    return voice;
}

static void PDS3_CloseVoice(tS3_audio_voice* voice) {
    if (voice == NULL) {
        return;
    }
    NXLock();
    voice->playing = 0;
    voice->looping = 0;
    voice->data = NULL;
    NXUnlock();
}

static void PDS3_CloseCDA(void) {
    NXLock();
    gCDA_voice.playing = 0;
    gCDA_voice.data = NULL;
    NXUnlock();
    if (gCDA_voice.owned_data != NULL) {
        free(gCDA_voice.owned_data);
        gCDA_voice.owned_data = NULL;
    }
    gCDA_voice.frames = 0;
    gCDA_paused = 0;
}

int PDS3Init(void) {
    SDL_AudioSpec desired;
    SDL_AudioSpec obtained;

    if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
        fprintf(stderr, "SDL audio init error: %s\n", SDL_GetError());
        return 0;
    }
    SDL_zero(desired);
    desired.freq = NX_OUTPUT_RATE;
    desired.format = AUDIO_S16SYS;
    desired.channels = 2;
    desired.samples = NX_OUTPUT_SAMPLES;
    desired.callback = NXAudioCallback;
    gDevice = SDL_OpenAudioDevice(NULL, 0, &desired, &obtained, 0);
    if (gDevice == 0) {
        fprintf(stderr, "SDL_OpenAudioDevice error: %s\n", SDL_GetError());
        return 0;
    }
    SDL_PauseAudioDevice(gDevice, 0);
    strcpy(gS3_path_separator, "/");
    strcpy(gS3_sound_folder_name, "SOUND");
    S3Enable();
    PDS3InitCDA();
    return 1;
}

void PDS3Stop(void) {
    PDS3_CloseCDA();
    if (gDevice != 0) {
        SDL_CloseAudioDevice(gDevice);
        gDevice = 0;
    }
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
}

int PDS3InitCDA(void) {
    SDL_PathInfo path_info;

    if (!SDL_GetPathInfo("MUSIC/Track02.ogg", &path_info) || path_info.type != SDL_PATHTYPE_FILE) {
        return 0;
    }
    S3EnableCDA();
    return 1;
}

const char* PDS3GetWorkingDirectory(void) {
    return ".";
}

void* PDS3CreateSoundBuffer(tS3_wav_info* pWav_info, void* pWav_buffer) {
    tS3_audio_sample* sample;

    (void)pWav_buffer;

    if (pWav_info == NULL || pWav_info->samples == NULL || pWav_info->wav_info_header == NULL
            || pWav_info->sample_size <= 0) {
        return NULL;
    }
    sample = (tS3_audio_sample*)malloc(sizeof(tS3_audio_sample));
    if (sample == NULL) {
        return NULL;
    }
    memset(sample, 0, sizeof(*sample));
    sample->size = (Uint32)pWav_info->sample_size;
    sample->data = (Uint8*)malloc(sample->size);
    if (sample->data == NULL) {
        free(sample);
        return NULL;
    }
    memcpy(sample->data, pWav_info->samples, sample->size);
    sample->freq = (int)pWav_info->wav_info_header->sample_rate;
    sample->channels = (int)pWav_info->wav_info_header->number_of_channels;
    sample->bits = pWav_info->wav_info_header->bits_per_sample >= 16 ? 16 : 8;
    if (sample->channels < 1) {
        sample->channels = 1;
    }
    return sample;
}

void PDS3ReleaseSound(tS3_descriptor* pSound_descriptor) {
    tS3_audio_sample* sample;
    int i;

    if (pSound_descriptor == NULL || pSound_descriptor->pd_handle == NULL) {
        return;
    }
    sample = (tS3_audio_sample*)pSound_descriptor->pd_handle;
    /* no voice may keep reading a buffer that is about to be freed */
    NXLock();
    for (i = 0; i < gVoice_count; i++) {
        if (gVoices[i]->data == sample->data) {
            gVoices[i]->playing = 0;
            gVoices[i]->data = NULL;
        }
    }
    NXUnlock();
    if (sample->data != NULL) {
        free(sample->data);
    }
    free(sample);
    pSound_descriptor->pd_handle = NULL;
}

int PDReverseAudio(tS3_channel* pChannel) {
    tS3_audio_sample* sample;
    tS3_audio_voice* voice;
    Uint32 frame_bytes;
    Uint32 frames;
    Uint32 i;
    Uint8* tmp;

    if (pChannel == NULL || pChannel->descriptor == NULL) {
        return 1;
    }
    sample = (tS3_audio_sample*)pChannel->descriptor->pd_handle;
    if (sample == NULL || sample->data == NULL || sample->size == 0) {
        return 1;
    }
    /* reverse whole frames: reversing bytes would swap the halves of 16-bit samples */
    frame_bytes = (Uint32)(sample->channels * (sample->bits / 8));
    frames = sample->size / frame_bytes;
    tmp = (Uint8*)malloc(frame_bytes);
    if (tmp == NULL) {
        return 1;
    }
    NXLock();
    for (i = 0; i < frames / 2; i++) {
        Uint8* a = sample->data + (size_t)i * frame_bytes;
        Uint8* b = sample->data + (size_t)(frames - 1 - i) * frame_bytes;

        memcpy(tmp, a, frame_bytes);
        memcpy(a, b, frame_bytes);
        memcpy(b, tmp, frame_bytes);
    }
    NXUnlock();
    free(tmp);
    voice = (tS3_audio_voice*)pChannel->type_struct_sample;
    if (voice != NULL && voice->playing) {
        NXLock();
        voice->position = 0.0;
        NXUnlock();
    }
    return 0;
}

int PDS3PlaySample(tS3_channel* pChannel) {
    tS3_audio_sample* sample;
    tS3_audio_voice* voice;

    if (pChannel == NULL || pChannel->descriptor == NULL) {
        return 1;
    }
    if (pChannel->descriptor->type != 0) {
        return 1;
    }
    sample = (tS3_audio_sample*)pChannel->descriptor->pd_handle;
    if (sample == NULL || sample->data == NULL || sample->size == 0 || gDevice == 0) {
        return 1;
    }
    voice = PDS3_GetVoice(pChannel);
    if (voice == NULL) {
        return 1;
    }

    NXLock();
    voice->playing = 0;
    voice->data = sample->data;
    voice->channels = sample->channels;
    voice->bits = sample->bits;
    voice->frames = sample->size / (Uint32)(sample->channels * (sample->bits / 8));
    voice->position = 0.0;
    voice->step = (double)(sample->freq > 0 ? sample->freq : NX_OUTPUT_RATE) / NX_OUTPUT_RATE;
    voice->looping = (pChannel->repetitions == 0);
    NXUnlock();

    PDS3UpdateChannelVolume(pChannel);
    PDS3UpdateChannelFrequency(pChannel);

    NXLock();
    voice->playing = 1;
    NXUnlock();
    return 1;
}

int PDS3IsSamplePlaying(tS3_channel* pChannel) {
    tS3_audio_voice* voice;

    if (pChannel == NULL) {
        return 0;
    }
    voice = (tS3_audio_voice*)pChannel->type_struct_sample;
    if (voice == NULL || !voice->playing) {
        PDS3StopSampleChannel(pChannel);
        return 0;
    }
    return 1;
}

int PDS3StopSampleChannel(tS3_channel* pChannel) {
    tS3_audio_voice* voice;

    if (pChannel == NULL) {
        return 1;
    }
    if (pChannel->descriptor != NULL && pChannel->descriptor->type == pChannel->type
            && pChannel->descriptor->pd_handle != NULL) {
        voice = (tS3_audio_voice*)pChannel->type_struct_sample;
        if (voice != NULL) {
            PDS3_CloseVoice(voice);
        }
        if (gS3_callbacks.on_sample_channel_stop != NULL && pChannel->active) {
            gS3_callbacks.on_sample_channel_stop(pChannel);
        }
    }
    if (pChannel->active) {
        pChannel->needs_service = 1;
    }
    return 1;
}

int PDS3UpdateChannelVolume(tS3_channel* pChannel) {
    tS3_audio_voice* voice;
    int volume;
    int pan;

    if (pChannel == NULL) {
        return 1;
    }
    if (pChannel->type == 2) {
        if (pChannel->owner_outlet != NULL) {
            PDS3UpdateCDAVolume(pChannel, pChannel->owner_outlet->volume);
        }
        return 1;
    }
    if (pChannel->type != 0) {
        return 1;
    }
    if (pChannel->descriptor == NULL || pChannel->descriptor->type != pChannel->type
            || pChannel->owner_outlet == NULL) {
        return 1;
    }
    voice = (tS3_audio_voice*)pChannel->type_struct_sample;
    if (voice == NULL) {
        return 1;
    }
    volume = (int)(pChannel->owner_outlet->volume / 255.0f * pChannel->volume_multiplier);
    if (volume < 0) {
        volume = 0;
    }
    if (volume > gS3_audio_max_volume) {
        volume = gS3_audio_max_volume;
    }
    NXLock();
    voice->gain = volume * 256 / 255;
    if (voice->gain < 13 && volume != 0) {
        voice->gain = 13; /* a non-zero volume never drops below a 0.05 gain */
    }
    NXUnlock();
    if (volume != 0 && pChannel->spatial_sound) {
        pan = (int)(pChannel->field_0x28 * 9999.0f);
        if (pan < -9999) {
            pan = -9999;
        }
        if (pan > 9999) {
            pan = 9999;
        }
        NXLock();
        NXSetPan(voice, pan);
        NXUnlock();
        if (gS3_callbacks.on_sample_channel_set_pan != NULL) {
            gS3_callbacks.on_sample_channel_set_pan(pChannel, pChannel->field_0x28);
        }
    }
    return 1;
}

int PDS3UpdateChannelFrequency(tS3_channel* pChannel) {
    tS3_audio_voice* voice;

    if (pChannel == NULL) {
        return 1;
    }
    if (pChannel->type != 0 || pChannel->descriptor == NULL || pChannel->descriptor->type != pChannel->type) {
        return 1;
    }
    voice = (tS3_audio_voice*)pChannel->type_struct_sample;
    if (voice == NULL || pChannel->rate <= 0) {
        return 1;
    }
    NXLock();
    voice->step = (double)pChannel->rate / NX_OUTPUT_RATE;
    NXUnlock();
    return 1;
}

int PDS3Return0_C(tS3_channel* pChannel) {
    (void)pChannel;
    return 0;
}

int PDS3Return0_B(void) {
    return 0;
}

int PDS3StopMidiChannel(tS3_channel* pChannel) {
    (void)pChannel;
    return 0;
}

int PDS3MuteMidiChannel(tS3_channel* pChannel) {
    (void)pChannel;
    return 0;
}

int PDS3UnmuteMidiChannel(tS3_channel* pChannel) {
    (void)pChannel;
    return 0;
}

int PDS3PauseMidiChannel(tS3_channel* pChannel) {
    (void)pChannel;
    return 0;
}

int PDS3ResumeMidiChannel(tS3_channel* pChannel) {
    (void)pChannel;
    return 0;
}

int PDS3UpdateMidiChannelPitch(tS3_channel* pChannel, int pPitch) {
    (void)pChannel;
    (void)pPitch;
    return 1;
}

int PDS3StopMidiChannelWrapper(tS3_channel* pChannel, int pArg2, int pArg3, int pArg4, int pArg5, int pArg6) {
    (void)pArg2;
    (void)pArg3;
    (void)pArg4;
    (void)pArg5;
    (void)pArg6;
    PDS3StopMidiChannel(pChannel);
    return 0;
}

/* Pausing keeps the position: the voice just stops being mixed. */
int PDS3PauseCDA(volatile undefined4 pUnused_arg) {
    (void)pUnused_arg;
    NXLock();
    if (gCDA_voice.playing && !gCDA_paused) {
        gCDA_voice.playing = 0;
        gCDA_paused = 1;
    }
    NXUnlock();
    return 0;
}

int PDS3ResumeCDA(tS3_channel* pChannel) {
    (void)pChannel;
    NXLock();
    if (gCDA_paused) {
        gCDA_voice.playing = 1;
        gCDA_paused = 0;
    }
    NXUnlock();
    return 0;
}

tS3_error_codes PDS3StartMidiChannel(tS3_channel* pChannel) {
    (void)pChannel;
    return eS3_error_memory;
}

int PDS3IsMIDIStopped(tS3_channel* pChannel) {
    (void)pChannel;
    return 1;
}

int PDS3StopCDAChannel(tS3_channel* pChannel) {
    (void)pChannel;
    PDS3_CloseCDA();
    return 0;
}

tS3_error_codes PDS3PlayCDAChannel(tS3_channel* pChannel) {
    char path[256];
    char* endptr;
    int track;
    int channels;
    int sample_rate;
    int sample_count;
    short* decoded;
    SDL_PathInfo path_info;

    if (pChannel == NULL || pChannel->descriptor == NULL || pChannel->descriptor->path == NULL || gDevice == 0) {
        return eS3_error_start_cda;
    }
    track = (int)strtoul(pChannel->descriptor->path, &endptr, 10);
    if (endptr == pChannel->descriptor->path) {
        return eS3_error_start_cda;
    }
    snprintf(path, sizeof(path), "MUSIC/Track%02d.ogg", track);
    if (!SDL_GetPathInfo(path, &path_info) || path_info.type != SDL_PATHTYPE_FILE) {
        return eS3_error_start_cda;
    }

    decoded = NULL;
    sample_count = stb_vorbis_decode_filename(path, &channels, &sample_rate, &decoded);
    if (sample_count <= 0 || decoded == NULL || channels <= 0 || sample_rate <= 0) {
        if (decoded != NULL) {
            free(decoded);
        }
        return eS3_error_start_cda;
    }

    PDS3_CloseCDA();

    NXLock();
    gCDA_voice.owned_data = (Uint8*)decoded;
    gCDA_voice.data = gCDA_voice.owned_data;
    gCDA_voice.frames = (Uint32)sample_count;
    gCDA_voice.channels = channels;
    gCDA_voice.bits = 16;
    gCDA_voice.position = 0.0;
    gCDA_voice.step = (double)sample_rate / NX_OUTPUT_RATE;
    gCDA_voice.looping = 0;
    gCDA_voice.gain = 256;
    NXSetPan(&gCDA_voice, 0);
    if (pChannel->owner_outlet != NULL) {
        int volume = pChannel->owner_outlet->volume;

        if (volume < 0) {
            volume = 0;
        }
        if (volume > gS3_audio_max_volume) {
            volume = gS3_audio_max_volume;
        }
        gCDA_voice.gain = volume * 256 / 255;
    }
    gCDA_voice.playing = 1;
    NXUnlock();
    return eS3_error_none;
}

void PDS3ServiceCDA(int pDelta_time) {
    tS3_outlet* o;
    tS3_channel* c;

    (void)pDelta_time;
    PDS3IsCDAPlaying();

    for (o = gS3_state.outlets; o != NULL; o = o->next) {
        for (c = o->channel_list; c != NULL; c = c->next) {
            S3ServiceChannel(c);
        }
    }
}

void PDS3UpdateCDAVolume(tS3_channel* pChannel, int pVolume) {
    (void)pChannel;
    if (pVolume < 0) {
        pVolume = 0;
    }
    if (pVolume > gS3_audio_max_volume) {
        pVolume = gS3_audio_max_volume;
    }
    NXLock();
    gCDA_voice.gain = pVolume * 256 / 255;
    NXUnlock();
}

int PDS3IsCDAPlaying(void) {
    return (gCDA_voice.playing || gCDA_paused) ? 1 : 0;
}
