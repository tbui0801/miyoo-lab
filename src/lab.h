/* lab.h: what the SDL drivers and the engine (lab.c, preloaded into every ARM program) say to each other. */
#ifndef LAB_H
#define LAB_H
#include <stdint.h>
#pragma weak lab_present
#pragma weak lab_key
#pragma weak lab_sound
/* a finished picture: 16, 24 or 32 bits a pixel */
void lab_present(const void *px, int w, int h, int pitch, int bpp, uint32_t r, uint32_t g, uint32_t b);
/* the next button change since the last call: 1 and the button's number (lab.c's table), or 0 */
int lab_key(int *button, int *down);
/* sound the program made */
void lab_sound(const void *data, int bytes, int freq, int channels, int bits);
/* to count.c, by a system call that Linux does not have: a picture ends; the thread's work is the lab's own (OFF, ON);
 * the script's section begins; where the screen's memory is */
#define LAB_CALL 9999
enum { LAB_PICTURE = 1, LAB_OFF, LAB_ON, LAB_SECTION, LAB_SCREEN };
#endif
