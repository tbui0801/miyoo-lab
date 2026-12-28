/* SDL 1.2 audio driver "lab": plays to nobody at the right pace, and hands the sound to the engine. Takes the place of
 * SDL's dummy driver (src/audio/dummy), whose structure it follows (SDL 1.2, LGPL 2.1; so is this file). */
#include "SDL_config.h"
#include "SDL_audio.h"
#include "SDL_timer.h"
#include "../SDL_audiomem.h"
#include "../SDL_audio_c.h"
#include "../SDL_audiodev_c.h"
#include "SDL_dummyaudio.h"
#include "lab.h"

static double due; /* ms: when the next buffer may go out */
static int Available(void) { return 1; }
static void Delete(SDL_AudioDevice *d) { SDL_free(d->hidden); SDL_free(d); }
static void WaitAudio(_THIS)
{
    const double now = SDL_GetTicks(), len = this->spec.samples * 1000.0 / this->spec.freq;
    if (due < now - 200) due = now; /* far behind: start again from here */
    if (due > now + len) SDL_Delay((Uint32)(due - now - len));
    due += len;
}
static void PlayAudio(_THIS)
{
    if (lab_sound) lab_sound(this->hidden->mixbuf, this->hidden->mixlen, this->spec.freq, this->spec.channels, this->spec.format & 0xFF);
}
static Uint8 *GetAudioBuf(_THIS) { return this->hidden->mixbuf; }
static void CloseAudio(_THIS) { if (this->hidden->mixbuf) SDL_FreeAudioMem(this->hidden->mixbuf); this->hidden->mixbuf = NULL; }
static int OpenAudio(_THIS, SDL_AudioSpec *spec)
{
    spec->format = AUDIO_S16LSB; /* the Mini's sound takes 16 bits */
    SDL_CalculateAudioSpec(spec);
    this->hidden->mixlen = spec->size;
    this->hidden->mixbuf = SDL_AllocAudioMem(spec->size);
    if (this->hidden->mixbuf == NULL) return -1;
    SDL_memset(this->hidden->mixbuf, spec->silence, spec->size);
    due = SDL_GetTicks();
    return 0;
}
static SDL_AudioDevice *Create(int index)
{
    SDL_AudioDevice *d = SDL_calloc(1, sizeof(*d));
    if (d) d->hidden = SDL_calloc(1, sizeof(*d->hidden));
    if (d == NULL || d->hidden == NULL) { SDL_free(d); SDL_OutOfMemory(); return NULL; }
    d->OpenAudio = OpenAudio; d->WaitAudio = WaitAudio; d->PlayAudio = PlayAudio; d->GetAudioBuf = GetAudioBuf;
    d->CloseAudio = CloseAudio; d->free = Delete;
    return d;
}
AudioBootStrap DUMMYAUD_bootstrap = { "lab", "miyoo-lab sound", Available, Create };
