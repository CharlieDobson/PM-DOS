/*
 * XFMT.H - what F_DOCX.C and F_ODT.C have in common: the two formats
 * that are XML in a ZIP.
 *
 * A style, or a paragraph or run of the file, is read as "what it
 * gives": a set of properties and a mask of which are given (XCHP and
 * each format's own XPAP), laid one over another in the order the
 * format says.  The strings a reading keeps go one after another in
 * one block (XPOOL).  A table is written on a grid of column edges.
 */
#ifndef XFMT_H
#define XFMT_H

#include "fmt.h"
#include "zip.h"
#include "xml.h"

/* ------------------------------------------------------------------ */
/* character properties, given or not                                  */
/* ------------------------------------------------------------------ */

#define XC_FONT         0x01
#define XC_SIZE         0x02
#define XC_COLOR        0x04
#define XC_HILITE       0x08
#define XC_UNDER        0x10
#define XC_VERT         0x20

#define CF_TOGGLES      (CF_BOLD | CF_ITALIC | CF_STRIKE | CF_HIDDEN | CF_SMALLCAPS | \
                         CF_ALLCAPS | CF_OUTLINE | CF_SHADOW)

typedef struct {
    uint16_t set;               /* XC_*: which of the members below are given */
    uint16_t tog_set;           /* which of CF_TOGGLES are given... */
    uint16_t tog;               /* ...and whether each is on */
    uint16_t font, size;
    uint16_t under;             /* CF_UNDER, CF_DUNDER, CF_WUNDER or 0 for none */
    uint16_t vert;              /* CF_SUPER, CF_SUB or 0 for neither */
    uint8_t  hilite;
    uint8_t  spare;
    uint32_t color;
} XCHP;

/* src laid over dst.  "toggle": src is a character style over a
   paragraph's - an on/off property it has on turns over what is
   there, as Word has it; otherwise it is simply what src says */
void     xchp_over( XCHP *dst, const XCHP *src, int toggle );
void     xchp_chp( const XCHP *from, CHP *chp );

/* ------------------------------------------------------------------ */
/* paragraph properties: the bits both formats' XPAP have              */
/* ------------------------------------------------------------------ */

#define XP_ALIGN        0x0001
#define XP_LEFT         0x0002
#define XP_RIGHT        0x0004
#define XP_FIRST        0x0008
#define XP_BEFORE       0x0010
#define XP_AFTER        0x0020
#define XP_LINE         0x0040  /* each format's own bits start at 0x0080 */

#define PF_GIVEN        (PF_KEEP | PF_KEEPNEXT | PF_PAGEBEFORE | PF_BORDER_TOP | PF_BORDER_BOT | \
                         PF_BORDER_LEFT | PF_BORDER_RIGHT)

/* a style's tabs, read into a block on the stack, put in one of its
   own in place of the one it had (*keep, *count); with no memory,
   none and *nomem set */
void     xf_tabs_keep( WTAB **keep, uint8_t *count, const WTAB *tabs, int ntabs, int *nomem );

/* ------------------------------------------------------------------ */
/* reading                                                             */
/* ------------------------------------------------------------------ */

/* the strings kept for as long as a reading lasts, one after another:
   place 0 is "", so a string that was never given is one */
typedef struct {
    char        *text;
    unsigned int len, cap;
} XPOOL;

int          xf_pool_start( XPOOL *pool );      /* 0: no memory */
/* a string kept -> where it is; 0 for "" or NULL, and when there is
   no memory (*nomem set then) */
unsigned int xf_pool_add( XPOOL *pool, const char *text, int *nomem );

/* a namespace as a reader knows it: one spelling of its URI, and the
   number xml_ns is to give it */
typedef struct {
    const char *uri;
    int         id;
} XSPACE;

/* an XML reader on a part with the "count" namespaces registered:
   NULL, and *nomem set, if there is no memory */
XML         *xf_xml( const uint8_t *data, uint32_t len, const XSPACE *spaces, unsigned int count, int *nomem );

/* a whole number, with a sign perhaps: 0 if there are no digits */
int          xf_int( const char *text, int *out );

/* what kind of picture some bytes are: IMG_* */
int          xf_sniff( const uint8_t *data, uint32_t len );

/* a story's last paragraph, NULL while it has none */
WPARA       *xf_last_para( const STORY *story );

/* ------------------------------------------------------------------ */
/* writing                                                             */
/* ------------------------------------------------------------------ */

#define MAX_GRIDW       63      /* the columns a table may have */
#define DRAIN_AT        32768UL /* a part goes to the archive this much at a time */

/* what a part has waiting in memory goes to the archive: all of it, or
   only once there is DRAIN_AT of it.  0 if that failed */
int          xf_drain( OUT *part, ZIPW *zipw, int all );

/* a table's column edges, kept in order with no two alike: the count
   after "pos" is added */
int          xf_grid_add( int *grid, int count, int pos );
/* which edge a place is: the last one not past it */
int          xf_grid_at( const int *grid, int count, int pos );

/* the one underline, and the one of superscript and subscript, that
   CF_ flags come to */
uint16_t     xf_under( uint16_t flags );
uint16_t     xf_vert( uint16_t flags );

#endif
