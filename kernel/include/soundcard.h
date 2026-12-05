/* shared by the mixer (sound.c) and the sound card drivers */
#ifndef SOUNDCARD_H
#define SOUNDCARD_H
#include "kernel.h"

struct sound_card {
    const char *name;
    int rate;                      /* frames per second; frames are 16-bit stereo */
    uint32_t frames;               /* ring size in frames, a multiple of 1024 */
    uint8_t *pages[32];            /* the ring, 4 KiB (1024 frames) per page */
    uint32_t (*position)(void);    /* the frame the card is playing */
};

bool hda_init(struct sound_card *c);
bool sb16_init(struct sound_card *c);
#endif
