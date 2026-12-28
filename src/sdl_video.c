/* SDL 1.2 video driver "lab": the screen goes to the engine, the buttons come from it. Takes the place of SDL's dummy
 * driver (src/video/dummy), whose structure it follows (SDL 1.2, LGPL 2.1; so is this file). */
#include "SDL_config.h"
#include "SDL_video.h"
#include "SDL_mouse.h"
#include "../SDL_sysvideo.h"
#include "../SDL_pixels_c.h"
#include "../../events/SDL_events_c.h"
#include "SDL_nullvideo.h"
#include "lab.h"

/* the Miyoo's buttons as its SDL reports them, in lab.c's order */
static const SDLKey keys[] = { SDLK_UP, SDLK_DOWN, SDLK_LEFT, SDLK_RIGHT, SDLK_SPACE, SDLK_LCTRL, SDLK_LSHIFT, SDLK_LALT,
    SDLK_e, SDLK_t, SDLK_TAB, SDLK_BACKSPACE, SDLK_RCTRL, SDLK_RETURN, SDLK_ESCAPE, SDLK_POWER };

static int Available(void) { return 1; }
static void Delete(SDL_VideoDevice *d) { SDL_free(d->hidden); SDL_free(d); }
static int VideoInit(_THIS, SDL_PixelFormat *f)
{
    f->BitsPerPixel = 32; f->BytesPerPixel = 4;
    f->Rmask = 0xFF0000; f->Gmask = 0xFF00; f->Bmask = 0xFF;
    return 0;
}
static SDL_Rect **ListModes(_THIS, SDL_PixelFormat *f, Uint32 flags) { return (SDL_Rect **)-1; }
static SDL_Surface *SetVideoMode(_THIS, SDL_Surface *s, int w, int h, int bpp, Uint32 flags)
{
    const int bytes = (bpp + 7) / 8;
    void *p = SDL_calloc(h, w * bytes);
    if (p == NULL) { SDL_OutOfMemory(); return NULL; }
    if (!SDL_ReallocFormat(s, bpp, bpp == 16 ? 0xF800 : 0xFF0000, bpp == 16 ? 0x7E0 : 0xFF00, bpp == 16 ? 0x1F : 0xFF, 0)) {
        SDL_free(p); return NULL;
    }
    SDL_free(this->hidden->buffer);
    this->hidden->buffer = p; this->hidden->w = w; this->hidden->h = h;
    s->flags = flags & SDL_FULLSCREEN;
    s->w = w; s->h = h; s->pitch = w * bytes; s->pixels = p;
    return s;
}
static int SetColors(_THIS, int first, int n, SDL_Color *c) { return 1; }
static void UpdateRects(_THIS, int n, SDL_Rect *r)
{
    const SDL_Surface *s = this->screen;
    if (lab_present && s && s->pixels)
        lab_present(s->pixels, s->w, s->h, s->pitch, s->format->BitsPerPixel, s->format->Rmask, s->format->Gmask, s->format->Bmask);
}
static void VideoQuit(_THIS)
{
    if (this->screen->pixels == this->hidden->buffer) this->screen->pixels = NULL;
    SDL_free(this->hidden->buffer);
    this->hidden->buffer = NULL;
}
static int AllocHW(_THIS, SDL_Surface *s) { return -1; }
static void FreeHW(_THIS, SDL_Surface *s) {}
static int LockHW(_THIS, SDL_Surface *s) { return 0; }
static void UnlockHW(_THIS, SDL_Surface *s) {}
static void InitOSKeymap(_THIS) {}
static void PumpEvents(_THIS)
{
    int button, down;
    while (lab_key && lab_key(&button, &down)) {
        SDL_keysym k;
        SDL_memset(&k, 0, sizeof(k));
        k.sym = keys[button];
        SDL_PrivateKeyboard(down ? SDL_PRESSED : SDL_RELEASED, &k);
    }
}
static SDL_VideoDevice *Create(int index)
{
    SDL_VideoDevice *d = SDL_calloc(1, sizeof(*d));
    if (d) d->hidden = SDL_calloc(1, sizeof(*d->hidden));
    if (d == NULL || d->hidden == NULL) { SDL_free(d); SDL_OutOfMemory(); return NULL; }
    d->VideoInit = VideoInit; d->ListModes = ListModes; d->SetVideoMode = SetVideoMode; d->SetColors = SetColors;
    d->UpdateRects = UpdateRects; d->VideoQuit = VideoQuit; d->AllocHWSurface = AllocHW; d->FreeHWSurface = FreeHW;
    d->LockHWSurface = LockHW; d->UnlockHWSurface = UnlockHW; d->InitOSKeymap = InitOSKeymap; d->PumpEvents = PumpEvents;
    d->free = Delete;
    return d;
}
VideoBootStrap DUMMY_bootstrap = { "lab", "miyoo-lab screen", Available, Create };
