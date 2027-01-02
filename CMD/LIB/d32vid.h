/*
 * D32VID.H - a graphics screen and the BIOS, for a program at ring 3,
 * which can reach neither (CMD\LIB\D32VID.C).  21h/F1h AL=1Fh sets a
 * mode and hands back a selector for its frame buffer, which the
 * program's DOSINT.ASM writes through (VID_PUT).  A VBE mode that has
 * no frame buffer - a VBE 1.2 BIOS's, on a card the kernel has found
 * no memory of - is drawn in through the kernel (sys_video_put).
 */
#ifndef D32VID_H
#define D32VID_H

#include "d32core.h"

/* the first megabyte: 1 if it was read */
int   sys_peek( uint32_t addr, void *buf, unsigned int len );

/* a BIOS call that only asks */
typedef struct {
    uint32_t eax, ebx, ecx, edx, esi, edi;
    uint16_t es, ds;
    uint32_t flags;
} BREGS;
int   sys_bios( int vector, BREGS *regs );  /* 1 = it was called */

/* VBE: its version (0200h is 2.0), or 0 when the video BIOS has none;
   and 4F01h's 256 bytes for one mode */
int   sys_vbe_version( uint16_t *modes, int max, int *count );
int   sys_vbe_mode( int mode, uint8_t *info );

/* ...in which the kernel says at VMODE_KERNEL what it can do with the
   mode itself: VMODE_WINDOWED, set it without VMODE_LFB for
   sys_video_put to draw in */
#define VMODE_KERNEL    0xFC                /* a dword */
#define VMODE_WINDOWED  0x0001

#define VMODE_LFB       0x4000
/* set a mode: a BIOS one below 100h, a VBE one with VMODE_LFB, or a
   VBE one without it when the mode is VMODE_WINDOWED.  -> the selector
   of its frame buffer, the bytes there and the bytes a scan line (0
   for a planar mode); 0 when the mode was set.  A mode set without
   VMODE_LFB has no selector (0): the bytes are one screen's. */
int   sys_video_set( uint32_t mode, uint32_t *selector, uint32_t *bytes, uint32_t *pitch );
/* Draw in a mode set without VMODE_LFB: each run is bytes of the
   program's, and where in video memory they go.  The kernel moves the
   BIOS's window as it copies, and every move is a trip to the BIOS -
   so hand over many runs at once, in the order they lie on the
   screen.  1 when they were drawn; nothing is drawn when any run
   reaches past the screen. */
typedef struct {
    uint32_t    at;             /* where in video memory */
    uint32_t    bytes;          /* how many */
    const void *from;           /* where they are */
} VIDRUN;
#define VIDRUN_MAX      64      /* the most one call takes */
int   sys_video_put( const VIDRUN *runs, int count );
/* ...gathered as a picture's changed lines are gone through.  "keeps"
   says the bytes stay where they are until sys_video_send - a run of
   the picture's own - so that the run can wait for a call that takes
   many; a run in a scratch line goes at once, with those before it.
   The list starts with a count of 0. */
typedef struct {
    VIDRUN      runs[VIDRUN_MAX];
    int         count;
} VIDLIST;
void  sys_video_add( VIDLIST *list, uint32_t at, const void *from, uint32_t bytes, int keeps );
void  sys_video_send( VIDLIST *list );      /* what is waiting, now */
void  sys_video_restore( void );            /* the text screen from before */
/* "count" DAC entries from "first": blue, green, red and a zero each,
   six bits a color */
int   sys_video_palette( int first, int count, const uint8_t *entries );
/* the code page DISPLAY.SYS shows, or -1: none, or no driver */
int   sys_screen_cp( void );

#endif
