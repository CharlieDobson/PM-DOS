/*
 * MACH.C - the machine a QBasic program thinks it is on: DEF SEG, PEEK,
 * POKE, VARPTR, VARSEG, SADD, VARPTR$, BLOAD, BSAVE, INP, OUT, WAIT, and
 * CALL ABSOLUTE.
 *
 * THERE IS NO REAL MODE HERE, so the first megabyte a program PEEKs and
 * POKEs is put together for it:
 *
 *   its own variables   VARSEG and VARPTR hand out places in "DGROUP",
 *                       the default DEF SEG, for what QBasic keeps there
 *                       - the module's data, the procedures' frames and
 *                       STATIC variables and string arrays (while they
 *                       fit), SADD's strings - and segments of their own
 *                       for the rest; PEEK and POKE there
 *                       reach the real bytes, and no further - but a
 *                       string variable reads as QBasic's descriptor
 *                       (the length, then SADD's offset), and a POKE to
 *                       its length sets the string's
 *   B800 and A000       the output screen: text pages, SCREEN 13's
 *                       picture (a byte a pixel), SCREEN 1 and 2's CGA
 *                       layout
 *   0040 and the ROMs   read from the machine (21h/F1h AL=20h); a POKE
 *                       to the keyboard buffer's head or tail empties
 *                       the program's key queue, which is what programs
 *                       that do it mean
 *
 * Anything else reads as 0 and takes nothing.
 *
 * PORTS go to the hardware - the kernel emulates a native program's IN
 * and OUT - except the keyboard controller's and A20's (60h, 64h, 92h),
 * which INP answers from the key queue and OUT ignores.
 *
 * CALL ABSOLUTE's machine code is carried out by CPU86.C, an 8086 in C,
 * on this same megabyte: a far call to the DEF SEG segment with DS, ES
 * and SS on DGROUP and each argument's offset there on the stack, as
 * QBasic makes it.  Its IN and OUT are INP's and OUT's, and the one
 * interrupt it can call is the mouse driver's (MOUSE.C); any other stops
 * the program with "Advanced feature unavailable".
 */
#include "qb.h"
#include "cpu86.h"

#define DGROUP      0x1000
#define SEG_FIRST   0x2000
#define SEG_LAST    0x9000

typedef struct {
    uint32_t lin;               /* where it starts in the first megabyte */
    uint8_t *base;
    uint32_t size;
    STR    **slot;              /* SADD's: the variable, which must still hold
                                   the string at base (else it maps nothing) */
} REGION;

#define MAX_REGIONS 128

/* string variables' slots in a region, kept beside the table so a region
   stays 16 bytes (QBRUN's BSS is stored in every program it makes):
   0 none, STRS_SOME (the lists say where), STRS_ALL (a string array's
   elements) */
#define STRS_SOME   1
#define STRS_ALL    2

static REGION   regions[MAX_REGIONS];
static uint8_t  region_strs[MAX_REGIONS];
static int      nregions;
static uint16_t next_seg = SEG_FIRST;
static uint32_t next_sadd;        /* SADD's strings go in DGROUP's top half */
static uint16_t def_seg = DGROUP;

/* the BIOS keyboard ring as a program sees it: 40:1A head, 40:1C tail,
   40:1E-3D the keys, 40:80 and 40:82 its start and end - a program may
   type keys into it, and con_poll_keys takes them */
static uint8_t kb_area[0x100];

/* CALL ABSOLUTE's stack and the arguments it had to copy, while a call
   is under way (and after one Ctrl+Break ended, until the next) */
static uint8_t *abs_work;

/* VARPTR$'s handles: the variables named so far */
#define MAX_VPS     256
static struct {
    void *addr;
    QTYPE type;
} vps[MAX_VPS];
static int nvps;

/* an area of the program's variables, and the lists that say where its
   string variables' and its arrays' slots are; a call's area begins with
   "nargs" addresses, its arguments' */
typedef struct {
    uint8_t            *data;
    uint32_t            size;
    const unsigned int *strs, *arrs;
    unsigned int        nstrs, narrs, nargs;
} AREA;

int       gfx_width_px( void );
uint8_t  *gfx_page( int page );
int       gfx_active_page( void );
void      gfx_poke_px( int page, int x, int y, int c );
void      gfx_changed( int page, int x0, int y0, int x1, int y1 );
void      con_page_changed( int page, unsigned int first, unsigned int count );
int       con_cols( void );
int       con_last_scan( void );
void      con_flush_keys( void );
int       con_bda_byte( uint32_t off );

void mem_reset_segs( void )
{
    xfree( abs_work );
    abs_work = NULL;
    mem_set( kb_area, 0, sizeof( kb_area ) );
    kb_area[0x1A] = kb_area[0x1C] = kb_area[0x80] = 0x1E;
    kb_area[0x82] = 0x3E;
    nregions = 0;
    next_seg = SEG_FIRST;
    next_sadd = 0;
    def_seg = DGROUP;
    nvps = 0;
}

/* area "index": the module's variables, each procedure's STATIC ones,
   the calls' under way.  0 = no more. */
static int area_get( unsigned int index, AREA *area )
{
    PROGRAM *prog = vm.prog;
    PROC *proc;

    area->nargs = 0;
    if ( index == 0 ) {
        area->data = vm.gdata;
        area->size = vm.gcap;
        area->strs = prog->grel_str;
        area->nstrs = prog->ngrel_str;
        area->arrs = prog->grel_arr;
        area->narrs = prog->ngrel_arr;
        return 1;
    }
    index--;
    if ( index < (unsigned int)prog->nprocs ) {
        proc = &prog->procs[index];
        area->data = proc->static_data;
        area->size = proc->static_data ? proc->static_size : 0;
        area->strs = proc->srel_str;
        area->nstrs = proc->nsrel_str;
        area->arrs = proc->srel_arr;
        area->narrs = proc->nsrel_arr;
        return 1;
    }
    index -= (unsigned int)prog->nprocs;
    if ( index < vm.nframes ) {
        proc = vm.frames[index].proc;
        area->data = vm.frames[index].mine;
        area->size = vm.frames[index].mine_size;
        area->strs = proc->rel_str;
        area->nstrs = proc->nrel_str;
        area->arrs = proc->rel_arr;
        area->narrs = proc->nrel_arr;
        area->nargs = (unsigned int)proc->nparams;
        return 1;
    }
    return 0;
}

/* DGROUP's own region: the module's data */
static int is_module( const REGION *r )
{
    return r->slot == NULL && r->lin == (uint32_t)DGROUP * 16;
}

static void region_drop( int i )
{
    unsigned int after = (unsigned int)(nregions - i - 1);

    mem_cpy( &regions[i], &regions[i + 1], after * sizeof( REGION ) );
    mem_cpy( &region_strs[i], &region_strs[i + 1], after );
    nregions--;
}

/* the region (registering it if new) for a block of memory: at "lin", or
   (0) in segments of its own; SADD's strings give their variable too;
   "strs" says which string variables' slots the block holds */
static REGION *region_for( uint8_t *base, uint32_t size, uint32_t lin, STR **slot, int strs )
{
    REGION *r;
    int i;
    uint32_t paras;

    for ( i = 0; i < nregions; i++ ) {
        if ( regions[i].base == base && regions[i].slot == slot ) {
            if ( size > regions[i].size ) {
                regions[i].size = size;
            }
            region_strs[i] = (uint8_t)strs;
            return &regions[i];
        }
    }
    if ( lin == 0 ) {
        paras = (size + 15) / 16;
        if ( (uint32_t)next_seg + paras > SEG_LAST ) {
            next_seg = SEG_FIRST;
        }
        lin = (uint32_t)next_seg * 16;
        next_seg = (uint16_t)(next_seg + paras + 1);
    }
    /* an older block given these addresses before goes: the newest is
       what they mean now (DGROUP, the module's data, stays) */
    for ( i = 0; i < nregions; ) {
        REGION *old = &regions[i];
        if ( old->lin < lin + size && lin < old->lin + old->size && !is_module( old ) ) {
            region_drop( i );
        } else {
            i++;
        }
    }
    if ( nregions == MAX_REGIONS ) {
        /* the oldest of SADD's strings goes - a string array's
           descriptors read one after another make many - or, with none,
           the oldest block but the module's data */
        for ( i = 0; i < nregions && regions[i].slot == NULL; i++ ) {
        }
        if ( i == nregions ) {
            i = is_module( &regions[0] ) ? 1 : 0;
        }
        region_drop( i );
    }
    region_strs[nregions] = (uint8_t)strs;
    r = &regions[nregions++];
    r->base = base;
    r->size = size;
    r->lin = lin;
    r->slot = slot;
    return r;
}

/* the region a byte of the first megabyte is in, the newest first; a
   SADD string's only while its variable still holds it */
static REGION *region_at( uint32_t lin )
{
    int i;

    for ( i = nregions - 1; i >= 0; i-- ) {
        REGION *r = &regions[i];
        if ( lin < r->lin || lin >= r->lin + r->size ) {
            continue;
        }
        if ( r->slot != NULL && (*r->slot == NULL || (uint8_t *)(*r->slot)->text != r->base
                                 || lin - r->lin >= (*r->slot)->len) ) {
            continue;
        }
        return r;
    }
    return NULL;
}

/* memory that is going (a frame, an array, the variables at CLEAR): what
   VARPTR, SADD and VARPTR$ said about it is forgotten */
void mem_forget( const uint8_t *lo, const uint8_t *hi )
{
    int i;

    if ( nregions == 0 && nvps == 0 ) {
        return;                                 /* every procedure return comes here */
    }
    for ( i = 0; i < nregions; ) {
        if ( (regions[i].base >= lo && regions[i].base < hi)
          || ((const uint8_t *)regions[i].slot >= lo && (const uint8_t *)regions[i].slot < hi) ) {
            region_drop( i );
        } else {
            i++;
        }
    }
    for ( i = 0; i < nvps; i++ ) {
        if ( (const uint8_t *)vps[i].addr >= lo && (const uint8_t *)vps[i].addr < hi ) {
            vps[i].addr = NULL;                 /* its handle stays taken, and is refused */
        }
    }
}

/* ------------------------------------------------------------------ */
/* DGROUP                                                              */
/* ------------------------------------------------------------------ */

/* DGROUP, the default segment, holds what QBasic keeps there: the
   module's data from offset 0 (and the room the Immediate window's
   variables have), SADD's strings in the top half, and between the two
   the room for a procedure's frames and STATIC variables and for string
   arrays, each given a place when VARPTR or VARSEG first asks about it.
   A block that does not fit there gets a segment of its own. */

/* where SADD's strings go in DGROUP: above the module's data and the
   room the Immediate window's variables have */
static uint32_t sadd_low( void )
{
    uint32_t low = (vm.gcap + 15) & ~15UL;

    if ( low < 0x8000UL ) {
        low = 0x8000UL;
    }
    if ( low > 0xF000UL ) {
        low = 0xF000UL;                         /* a module of 60K: at least 4K of room */
    }
    return low;
}

/* the room's bottom; its top is sadd_low() (no room when this is not
   below it) */
static uint32_t room_low( void )
{
    return (vm.gcap + 15) & ~15UL;
}

/* is [lin, lin + size) clear of every region? */
static int lin_clear( uint32_t lin, uint32_t size )
{
    int i;

    for ( i = 0; i < nregions; i++ ) {
        if ( regions[i].lin < lin + size && lin < regions[i].lin + regions[i].size ) {
            return 0;
        }
    }
    return 1;
}

/* the lowest clear place in the room for a block of "size" bytes, on a
   paragraph: its linear address, or 0 for none */
static uint32_t room_fit( uint32_t size )
{
    uint32_t at = room_low(), top = sadd_low(), lin;
    int i;

    for ( ;; ) {
        if ( at >= top || size > top - at ) {
            return 0;
        }
        lin = (uint32_t)DGROUP * 16 + at;
        for ( i = 0; i < nregions; i++ ) {
            if ( regions[i].lin < lin + size && lin < regions[i].lin + regions[i].size ) {
                break;
            }
        }
        if ( i == nregions ) {
            return lin;
        }
        /* past the block in the way (it ends above "at", so this moves up) */
        at = (regions[i].lin + regions[i].size - (uint32_t)DGROUP * 16 + 15) & ~15UL;
    }
}

/* a frame's place in the room: the frames go down from its top as the
   calls' stack does, so a deeper call's variables are lower and a call
   at the same depth has the same place.  0 = below the room. */
static uint32_t frame_lin( const FRAME *frame )
{
    uint32_t top = sadd_low(), low = room_low();
    uint32_t end = (uint32_t)(frame->mine - vm.farena) + frame->mine_size;

    if ( low >= top || end > top - low ) {
        return 0;
    }
    return (uint32_t)DGROUP * 16 + (top - end);
}

/* the call whose frame holds "addr", or NULL */
static FRAME *frame_at( const uint8_t *addr )
{
    unsigned int k;

    for ( k = vm.nframes; k-- > 0; ) {
        FRAME *frame = &vm.frames[k];
        if ( addr >= frame->mine && addr < frame->mine + frame->mine_size ) {
            return frame;
        }
    }
    return NULL;
}

#define ROOM_FIT    1           /* (no DGROUP address: DGROUP starts at 10000h) */

/* The region of a block QBasic keeps in DGROUP: the one it was given
   before, else a place in the room - "lin", or with ROOM_FIT the lowest
   clear one - if that is clear, else a segment of its own (lin 0). */
static REGION *dgroup_block( uint8_t *base, uint32_t size, uint32_t lin, int strs )
{
    int i;

    for ( i = nregions - 1; i >= 0; i-- ) {
        if ( regions[i].base == base && regions[i].slot == NULL ) {
            if ( regions[i].size == size ) {
                region_strs[i] = (uint8_t)strs;
                return &regions[i];
            }
            region_drop( i );                   /* (not this block's: never grown in place) */
            break;
        }
    }
    if ( lin == ROOM_FIT ) {
        lin = room_fit( size );
    } else if ( lin != 0 && !lin_clear( lin, size ) ) {
        lin = 0;
    }
    return region_for( base, size, lin, NULL, strs );
}

/* where a variable is, as segment and offset */
static void address_of( uint8_t *addr, uint16_t *seg, uint32_t *off )
{
    PROGRAM *prog = vm.prog;
    REGION *r = NULL;
    FRAME *frame;
    int i;

    if ( addr >= vm.gdata && addr < vm.gdata + prog->gsize && prog->gsize <= 0xFFF0UL ) {
        r = region_for( vm.gdata, prog->gsize, (uint32_t)DGROUP * 16, NULL, STRS_SOME );
    } else if ( addr >= vm.farena && addr < vm.farena + vm.fcap ) {
        frame = frame_at( addr );
        if ( frame != NULL ) {
            r = dgroup_block( frame->mine, frame->mine_size, frame_lin( frame ), STRS_SOME );
        }
    } else {
        for ( i = 0; i < prog->nprocs && r == NULL; i++ ) {
            PROC *proc = &prog->procs[i];
            if ( proc->static_data && addr >= proc->static_data && addr < proc->static_data + proc->static_size ) {
                r = dgroup_block( proc->static_data, proc->static_size, ROOM_FIT, STRS_SOME );
            }
        }
    }
    if ( r == NULL ) {
        /* an array's element, or anything else: a block of the heap */
        for ( i = nregions - 1; i >= 0; i-- ) {
            if ( regions[i].slot == NULL && addr >= regions[i].base && addr < regions[i].base + regions[i].size ) {
                r = &regions[i];
                break;
            }
        }
        if ( r == NULL ) {
            uint32_t size = 16;
            if ( addr < vm.gdata || addr >= vm.gdata + vm.gcap ) {
                *seg = 0;                       /* no block known to hold it */
                *off = 0;
                return;
            }
            if ( size > (uint32_t)(vm.gdata + vm.gcap - addr) ) {
                size = (uint32_t)(vm.gdata + vm.gcap - addr); /* not past the module's data */
            }
            r = region_for( addr, size, 0, NULL, STRS_SOME ); /* (the module's data) */
        }
    }
    if ( r->lin >= (uint32_t)DGROUP * 16 && r->lin < (uint32_t)DGROUP * 16 + 0x10000UL ) {
        *seg = DGROUP;                          /* (every block there ends below 64K) */
        *off = r->lin - (uint32_t)DGROUP * 16 + (uint32_t)(addr - r->base);
        return;
    }
    *seg = (uint16_t)(r->lin >> 4);
    *off = (uint32_t)(addr - r->base) + (r->lin & 15);
    if ( *off > 0xFFFFUL ) {
        *seg = (uint16_t)(*seg + (*off >> 4));
        *off &= 15;
    }
}

/* VARPTR, VARSEG and SADD take the variable's address; an array's
   element is registered with its whole array - a string array in DGROUP,
   as QBasic keeps it, any other in a segment of its own */
static void register_array_of( uint8_t *addr )
{
    AREA area;
    ARR *arr;
    unsigned int index, i;

    for ( index = 0; area_get( index, &area ); index++ ) {
        if ( area.size == 0 ) {
            continue;
        }
        for ( i = 0; i < area.narrs; i++ ) {
            arr = *(ARR **)(area.data + area.arrs[i]);
            if ( arr && addr >= arr->data && addr < arr->data + arr->count * arr->esize ) {
                if ( TKIND( arr->type ) == TY_STR ) {
                    dgroup_block( arr->data, arr->count * arr->esize, ROOM_FIT, STRS_ALL );
                } else {
                    region_for( arr->data, arr->count * arr->esize, 0, NULL, 0 );
                }
                return;
            }
        }
    }
}

void rtf_VARPTR( void )
{
    uint8_t *addr = (uint8_t *)POP_A();
    uint16_t seg;
    uint32_t off;

    register_array_of( addr );
    address_of( addr, &seg, &off );
    PUSH_L( (int32_t)(int16_t)(uint16_t)off );
}

void rtf_VARSEG( void )
{
    uint8_t *addr = (uint8_t *)POP_A();
    uint16_t seg;
    uint32_t off;

    register_array_of( addr );
    address_of( addr, &seg, &off );
    PUSH_L( (int32_t)(int16_t)seg );
}

/* A string variable's length set, its string made its own (qs_set_len).
   SADD's address for the variable stays when the text has to move.
   0 = no memory, and nothing changed. */
static int text_set_len( STR **slot, unsigned int len )
{
    STR *was = *slot;
    int i;

    if ( !qs_set_len( slot, len ) ) {
        return 0;
    }
    if ( was != NULL && *slot != was ) {
        for ( i = 0; i < nregions; i++ ) {
            if ( regions[i].slot == slot && regions[i].base == (uint8_t *)was->text ) {
                regions[i].base = (uint8_t *)(*slot)->text;
            }
        }
    }
    return 1;
}

/* a string variable about to be changed in place (MID$ =, LSET, GET):
   the string made its own, so that no other variable changes with it */
void mem_own( STR **slot )
{
    if ( !text_set_len( slot, QS_LEN( *slot ) ) ) {
        vm_error( E_OUT_OF_STRSPACE );
    }
}

/* the offset of a string variable's text, the string made its own first
   so a POKE into it changes this string and no other.  0 = no memory. */
static int sadd_of( STR **slot, uint32_t *off )
{
    REGION *r;
    uint32_t low = sadd_low(), len;
    int i;

    *off = 0;
    if ( *slot == NULL ) {
        return 1;
    }
    if ( !text_set_len( slot, (*slot)->len ) ) {
        return 0;
    }
    len = (*slot)->len;
    if ( len == 0 ) {
        len = 1;                                /* cut to nothing: it has its place */
    }
    if ( len > 0x10000UL - low ) {
        len = 0x10000UL - low;                  /* only what fits is reached */
    }
    for ( i = nregions - 1; i >= 0; i-- ) {
        r = &regions[i];
        if ( r->slot == slot && r->base == (uint8_t *)(*slot)->text ) {
            if ( len <= ((r->size + 15) & ~15UL) ) {
                if ( len > r->size ) {
                    r->size = len;              /* longer, and the room is its own */
                }
                *off = r->lin - (uint32_t)DGROUP * 16; /* asked before, the same string */
                return 1;
            }
            region_drop( i );                   /* too long for where it was */
        }
    }
    if ( next_sadd < low || next_sadd + len > 0x10000UL ) {
        next_sadd = low;
    }
    r = region_for( (uint8_t *)(*slot)->text, len, (uint32_t)DGROUP * 16 + next_sadd, slot, 0 );
    next_sadd += (len + 15) & ~15UL;
    *off = r->lin - (uint32_t)DGROUP * 16;
    return 1;
}

void rtf_SADD( void )
{
    STR **slot = (STR **)POP_A();
    uint32_t off;

    if ( !sadd_of( slot, &off ) ) {
        vm_error( E_OUT_OF_STRSPACE );
    }
    PUSH_L( QS_LEN( *slot ) ? (int32_t)(int16_t)(uint16_t)off : 0 );
}

/* VARPTR of a string variable: as any other's, for PEEK finds the
   descriptor by the lists (the name stays in the instruction set, so
   programs already made into .EXE files still CHAIN to new ones) */
void rtf_VARPTRSTR( void )
{
    rtf_VARPTR();
}

/* VARPTR$: a type byte and a handle, which DRAW and PLAY take back */
void rtf_VARPTRS( void )
{
    QTYPE type = (QTYPE)POP_L();
    void *addr = POP_A();
    char bytes[3];
    int i, code;

    for ( i = 0; i < nvps; i++ ) {
        if ( vps[i].addr == addr ) {
            break;
        }
    }
    if ( i == nvps ) {
        if ( nvps == MAX_VPS ) {
            nvps = 0;
        }
        i = nvps++;
        vps[i].addr = addr;
    }
    vps[i].type = type;                         /* a frame's address is another variable's later */
    switch ( TKIND( type ) ) {
    case TY_INT:    code = 2; break;
    case TY_LONG:   code = 20; break;
    case TY_SINGLE: code = 4; break;
    case TY_DOUBLE: code = 8; break;
    default:        code = 3; break;
    }
    bytes[0] = (char)code;
    bytes[1] = (char)(i & 0xFF);
    bytes[2] = (char)(i >> 8);
    PUSH_STR( qs_make( bytes, 3 ) );
}

STR **mem_varptr_string( const uint8_t *bytes, QTYPE *type, void **addr )
{
    int i = bytes[1] | (bytes[2] << 8);

    if ( i >= nvps || vps[i].addr == NULL ) {
        vm_error( E_ILLEGAL_CALL );             /* never given, or its variable has gone */
    }
    *type = vps[i].type;
    *addr = vps[i].addr;
    return TKIND( *type ) == TY_STR ? (STR **)vps[i].addr : NULL;
}

/* ------------------------------------------------------------------ */
/* PEEK and POKE                                                       */
/* ------------------------------------------------------------------ */

/* the first of the slots data + list[i] that [lo, hi) touches, or NULL */
static uint8_t *slot_touched( const AREA *area, const unsigned int *list, unsigned int count,
                              const uint8_t *lo, const uint8_t *hi )
{
    unsigned int i;

    for ( i = 0; i < count; i++ ) {
        uint8_t *slot = area->data + list[i];
        if ( slot < hi && lo < slot + sizeof( void * ) ) {
            return slot;
        }
    }
    return NULL;
}

/* What [lo, hi) of region r has in it.  A string variable's slot holds
   the string's pointer where QBasic has a descriptor (TO_STR, *slot: the
   first one); an array's holds the array's and a parameter's its
   argument's address (TO_PTR).  A byte written into one of those would
   leave the program pointing anywhere. */
#define TO_PLAIN    0
#define TO_STR      1
#define TO_PTR      2
static int touches( const REGION *r, uint8_t *lo, uint8_t *hi, STR ***slot )
{
    AREA area;
    unsigned int index;
    int what = TO_PLAIN;

    switch ( region_strs[r - regions] ) {
    case 0:
        return TO_PLAIN;
    case STRS_ALL:
        *slot = (STR **)(r->base + ((uint32_t)(lo - r->base) & ~(uint32_t)(sizeof( STR * ) - 1)));
        return TO_STR;
    }
    for ( index = 0; area_get( index, &area ); index++ ) {
        if ( area.size == 0 || area.data >= hi || lo >= area.data + area.size ) {
            continue;
        }
        *slot = (STR **)slot_touched( &area, area.strs, area.nstrs, lo, hi );
        if ( *slot != NULL ) {
            return TO_STR;
        }
        if ( lo < area.data + area.nargs * sizeof( void * )
          || slot_touched( &area, area.arrs, area.narrs, lo, hi ) != NULL ) {
            what = TO_PTR;
        }
    }
    return what;
}

/* a byte of a string variable's descriptor as QBasic has it: the length,
   then SADD's offset.  -1 = no memory to make the string its own. */
static int desc_peek( STR **slot, unsigned int part )
{
    uint32_t word = QS_LEN( *slot );

    if ( part >= 2 && !sadd_of( slot, &word ) ) {
        return -1;
    }
    return (int)(((part & 1) ? word >> 8 : word) & 0xFF);
}

/* A POKE to one: the length cuts the string, puts back what was cut, or
   makes the string longer.  A length no string has is not taken, nor is
   an offset: two variables would share their text, which ends QBasic
   itself with "String space corrupt".  -> 0, or the error */
static int desc_poke( STR **slot, unsigned int part, unsigned int val )
{
    unsigned int was = QS_LEN( *slot ), len;

    if ( part >= 2 ) {
        return 0;
    }
    len = part == 0 ? (was & 0xFF00) | val : (was & 0x00FF) | (val << 8);
    if ( len == was || len > STR_MAX ) {
        return 0;
    }
    return text_set_len( slot, len ) ? 0 : E_OUT_OF_STRSPACE;
}

/* a byte of a region: -1 for no memory (desc_peek) */
static int region_read( const REGION *r, uint32_t lin )
{
    uint8_t *at = r->base + (lin - r->lin);
    STR **slot;

    if ( touches( r, at, at + 1, &slot ) == TO_STR ) {
        return desc_peek( slot, (unsigned int)(at - (uint8_t *)slot) );
    }
    return *at;
}

/* a byte of the program's first megabyte: 0 where nothing is, -1 for no
   memory (desc_peek) */
static int mem_read( uint32_t lin )
{
    int mode = gfx_mode();
    uint8_t byte;
    REGION *r;

    r = region_at( lin );
    if ( r != NULL ) {
        return region_read( r, lin );
    }
    if ( lin >= 0xB8000UL && lin < 0xC0000UL && mode == 0 ) {
        uint32_t at = lin - 0xB8000UL, page_size = (uint32_t)con_rows() * (uint32_t)con_cols() * 2;
        int page = (int)(at / (page_size <= 2048 ? 2048 : page_size <= 4096 ? 4096 : 8192));
        uint32_t in = at % (page_size <= 2048 ? 2048 : page_size <= 4096 ? 4096 : 8192);
        uint16_t *cells = con_page_cells( page );
        if ( cells && in < page_size ) {
            return (in & 1) ? cells[in / 2] >> 8 : cells[in / 2] & 0xFF;
        }
        return 0;
    }
    if ( lin >= 0xA0000UL && lin < 0xAFA00UL && mode == 13 ) {
        return gfx_page( gfx_active_page() )[lin - 0xA0000UL];
    }
    if ( lin >= 0xB8000UL && lin < 0xBC000UL && (mode == 1 || mode == 2) ) {
        uint32_t at = lin - 0xB8000UL, row, col;
        uint8_t *pic = gfx_page( 0 );
        int bpp = mode == 1 ? 2 : 1, ppb = 8 / bpp, x, out = 0;
        row = (at & 0x1FFF) / 80 * 2 + (at >= 0x2000 ? 1 : 0);
        col = (at & 0x1FFF) % 80;
        if ( row >= 200 ) {
            return 0;
        }
        for ( x = 0; x < ppb; x++ ) {
            out = (out << bpp) | (pic[row * (uint32_t)gfx_width_px() + col * (uint32_t)ppb + (uint32_t)x] & ((1 << bpp) - 1));
        }
        return out;
    }
    if ( (lin >= 0x41AUL && lin < 0x43EUL) || (lin >= 0x480UL && lin < 0x484UL) ) {
        return kb_area[lin - 0x400UL];
    }
    if ( (lin >= 0x449UL && lin < 0x467UL) || (lin >= 0x484UL && lin < 0x487UL) ) {
        int byte = con_bda_byte( lin - 0x400UL );
        if ( byte >= 0 ) {
            return byte;                        /* the program's screen, not the IDE's */
        }
    }
    if ( lin < 0x500UL || lin >= 0xC0000UL ) {
        if ( sys_peek( lin, &byte, 1 ) ) {
            return byte;
        }
    }
    return 0;
}

/* "val" (0 to 255) into a byte of it.  -> 0, or the error */
static int mem_write( uint32_t lin, int val )
{
    int mode = gfx_mode();
    REGION *r;

    r = region_at( lin );
    if ( r != NULL ) {
        uint32_t off = lin - r->lin;
        STR **slot = r->slot;
        if ( slot != NULL ) {                   /* the text SADD gave */
            if ( !text_set_len( slot, (*slot)->len ) ) {
                return E_OUT_OF_STRSPACE;
            }
            (*slot)->text[off] = (char)val;
            file_field_changed( slot );         /* a FIELD's variable: its buffer too */
            return 0;
        }
        switch ( touches( r, r->base + off, r->base + off + 1, &slot ) ) {
        case TO_STR:
            return desc_poke( slot, (unsigned int)(r->base + off - (uint8_t *)slot), (unsigned int)val );
        case TO_PLAIN:
            r->base[off] = (uint8_t)val;
            break;
        }
        return 0;
    }
    if ( lin >= 0xB8000UL && lin < 0xC0000UL && mode == 0 ) {
        uint32_t at = lin - 0xB8000UL, page_size = (uint32_t)con_rows() * (uint32_t)con_cols() * 2;
        uint32_t stride = page_size <= 2048 ? 2048 : page_size <= 4096 ? 4096 : 8192;
        int page = (int)(at / stride);
        uint32_t in = at % stride;
        uint16_t *cells = con_page_cells( page );
        if ( cells && in < page_size ) {
            uint16_t *cell = &cells[in / 2];
            *cell = (in & 1) ? (uint16_t)((*cell & 0x00FF) | (val << 8)) : (uint16_t)((*cell & 0xFF00) | (uint8_t)val);
            con_page_changed( page, in / 2, 1 );
        }
        return 0;
    }
    if ( lin >= 0xA0000UL && lin < 0xAFA00UL && mode == 13 ) {
        uint32_t off = lin - 0xA0000UL;
        gfx_poke_px( gfx_active_page(), (int)(off % 320), (int)(off / 320), val );
        return 0;
    }
    if ( lin >= 0xB8000UL && lin < 0xBC000UL && (mode == 1 || mode == 2) ) {
        /* the CGA layout mem_read reads, the other way: even rows from
           B800:0000, odd ones from B800:2000, the leftmost pixel highest */
        uint32_t at = lin - 0xB8000UL, row, col;
        int bpp = mode == 1 ? 2 : 1, ppb = 8 / bpp, x;
        row = (at & 0x1FFF) / 80 * 2 + (at >= 0x2000 ? 1 : 0);
        col = (at & 0x1FFF) % 80;
        if ( row < 200 ) {
            for ( x = 0; x < ppb; x++ ) {
                gfx_poke_px( 0, (int)(col * (uint32_t)ppb) + x, (int)row,
                             (val >> ((ppb - 1 - x) * bpp)) & ((1 << bpp) - 1) );
            }
        }
        return 0;
    }
    if ( (lin >= 0x41AUL && lin < 0x43EUL) || (lin >= 0x480UL && lin < 0x484UL) ) {
        kb_area[lin - 0x400UL] = (uint8_t)val;
        if ( lin == 0x41AUL && kb_area[0x1A] == kb_area[0x1C] ) {
            con_flush_keys();                   /* POKE &H41A, PEEK(&H41C): the keys go */
        }
    }
    return 0;
}

/* keys a program typed into the ring, for con_poll_keys: -> a key or -1 */
int mach_ring_key( void )
{
    int head = kb_area[0x1A], tail = kb_area[0x1C], start = kb_area[0x80], end = kb_area[0x82], key;

    if ( head == tail || head < 0x1E || head > 0x3C ) {
        return -1;
    }
    key = kb_area[head] | (kb_area[head + 1] << 8);
    head += 2;
    if ( head >= end || head < start ) {
        head = start;
    }
    kb_area[0x1A] = (uint8_t)head;
    return key;
}

static uint32_t linear( int32_t off )
{
    if ( off < -32768L || off > 65535L ) {
        vm_error( E_OVERFLOW );      /* an offset is a word */
    }
    return (uint32_t)def_seg * 16 + ((uint32_t)off & 0xFFFFUL);
}

void rtf_PEEK( void )
{
    int v = mem_read( linear( POP_L() ) );

    if ( v < 0 ) {
        vm_error( E_OUT_OF_STRSPACE );
    }
    PUSH_L( v );
}

void rtf_POKE( void )
{
    int32_t val = POP_L();
    uint32_t lin = linear( POP_L() );
    int rc;

    if ( val < -32768L || val > 65535L ) {
        vm_error( E_OVERFLOW );
    }
    rc = mem_write( lin, (int)(val & 0xFF) ); /* 256 is no error in QBasic: the low byte */
    if ( rc != 0 ) {
        vm_error( rc );
    }
}

void rtf_DEFSEG( void )
{
    int32_t seg = POP_L();
    int given = (int)POP_L();

    if ( !given ) {
        def_seg = DGROUP;
        return;
    }
    if ( seg < -32768L || seg > 65535L ) {
        vm_error( E_OVERFLOW );
    }
    def_seg = (uint16_t)seg;
}

/* ------------------------------------------------------------------ */
/* BSAVE and BLOAD                                                     */
/* ------------------------------------------------------------------ */

/* BSAVE and BLOAD move a run of bytes at once when PEEK or POKE would
   find every byte of it in the same place and there is no string
   variable's descriptor in it (nor, for BLOAD, a slot POKE leaves
   alone): either one region with no newer one over the run - a SADD
   string's only within the string it holds now, and for BLOAD only when
   no other variable holds that too - or, in SCREEN 13 and under no
   region, A000's picture.  -> the run's first byte, or NULL: a byte at a
   time. */
static uint8_t *run_at( uint32_t lin, uint32_t count, int for_write )
{
    REGION *r;
    uint8_t *at;
    STR **slot;
    int i, what;

    if ( count == 0 ) {
        return NULL;
    }
    r = region_at( lin );
    if ( r == NULL ) {
        if ( gfx_mode() != 13 || lin < 0xA0000UL || lin + count > 0xAFA00UL ) {
            return NULL;
        }
        for ( i = 0; i < nregions; i++ ) {
            if ( regions[i].lin < lin + count && lin < regions[i].lin + regions[i].size ) {
                return NULL;
            }
        }
        return gfx_page( gfx_active_page() ) + (lin - 0xA0000UL);
    }
    if ( lin + count > r->lin + r->size
      || (r->slot != NULL && (lin + count - r->lin > (*r->slot)->len || (for_write && (*r->slot)->ref != 1))) ) {
        return NULL;
    }
    for ( i = (int)(r - regions) + 1; i < nregions; i++ ) {
        if ( regions[i].lin < lin + count && lin < regions[i].lin + regions[i].size ) {
            return NULL;
        }
    }
    at = r->base + (lin - r->lin);
    what = touches( r, at, at + count, &slot );
    return what == TO_STR || (for_write && what == TO_PTR) ? NULL : at;
}

/* BLOAD's run put into SCREEN 13's picture at A000: its lines marked */
static void screen13_changed( uint32_t lin, uint32_t count )
{
    uint32_t first = lin - 0xA0000UL, last = first + count - 1;
    int page = gfx_active_page(), y0 = (int)(first / 320), y1 = (int)(last / 320);

    if ( y0 == y1 ) {
        gfx_changed( page, (int)(first % 320), y0, (int)(last % 320), y0 );
        return;
    }
    gfx_changed( page, (int)(first % 320), y0, 319, y0 );
    if ( y1 > y0 + 1 ) {
        gfx_changed( page, 0, y0 + 1, 319, y1 - 1 );
    }
    gfx_changed( page, 0, y1, (int)(last % 320), y1 );
}

/* BSAVE file$, offset, length: FDh, the segment, the offset, the
   length, then the bytes */
void rtf_BSAVE( void )
{
    int32_t len = POP_L(), off = POP_L();
    STR *name = POP_STR();
    char path[PATH_MAX];
    uint8_t head[7], *buf, *run;
    uint32_t handle;
    unsigned int done, i;
    uint32_t lin;
    int rc;

    if ( QS_LEN( name ) == 0 || QS_LEN( name ) >= PATH_MAX ) {
        qs_release( name );
        vm_error( E_BAD_FILENAME );
    }
    mem_cpy( path, name->text, name->len );
    path[name->len] = 0;
    qs_release( name );
    if ( len < 0 || len > 65535L || off < -32768L || off > 65535L ) {
        vm_error( E_ILLEGAL_CALL );
    }
    buf = (uint8_t *)try_alloc( (unsigned int)len + 7 );
    if ( buf == NULL ) {
        vm_error( E_OUT_OF_MEMORY );
    }
    head[0] = 0xFD;
    head[1] = (uint8_t)def_seg;
    head[2] = (uint8_t)(def_seg >> 8);
    head[3] = (uint8_t)off;
    head[4] = (uint8_t)((uint32_t)off >> 8);
    head[5] = (uint8_t)len;
    head[6] = (uint8_t)((uint32_t)len >> 8);
    mem_cpy( buf, head, 7 );
    lin = (uint32_t)def_seg * 16 + ((uint32_t)off & 0xFFFF);
    run = run_at( lin, (uint32_t)len, 0 );
    if ( run != NULL ) {
        mem_cpy( buf + 7, run, (unsigned int)len );
    } else {
        for ( i = 0; i < (unsigned int)len; i++ ) {
            int v = mem_read( lin + i );
            if ( v < 0 ) {
                xfree( buf );
                vm_error( E_OUT_OF_STRSPACE );
            }
            buf[7 + i] = (uint8_t)v;
        }
    }
    rc = sys_create( path, &handle );
    if ( rc == 0 ) {
        rc = sys_write( handle, buf, (unsigned int)len + 7, &done );
        sys_close( handle );
    }
    xfree( buf );
    if ( rc != 0 ) {
        vm_error( qb_crit_or( rc == ERR_NOPATH ? E_PATH_NOT_FOUND : rc == ERR_DISKFULL ? E_DISK_FULL : E_PATH_FILE ) );
    }
}

/* BLOAD file$ [, offset]: where BSAVE took it from, or the offset in
   the DEF SEG segment */
void rtf_BLOAD( void )
{
    int32_t off = POP_L();
    int given = (int)POP_L();
    STR *name = POP_STR();
    char path[PATH_MAX];
    uint8_t head[7], *run;
    STR *data;
    uint32_t handle;
    unsigned int done, len, i;
    uint32_t lin;
    int rc, ok;

    if ( QS_LEN( name ) == 0 || QS_LEN( name ) >= PATH_MAX ) {
        qs_release( name );
        vm_error( E_BAD_FILENAME );
    }
    mem_cpy( path, name->text, name->len );
    path[name->len] = 0;
    qs_release( name );
    rc = sys_open( path, OPEN_READ, &handle );
    if ( rc != 0 ) {
        vm_error( qb_crit_or( rc == ERR_NOFILE ? E_FILE_NOT_FOUND : rc == ERR_NOPATH ? E_PATH_NOT_FOUND : E_PATH_FILE ) );
    }
    if ( sys_read( handle, head, 7, &done ) != 0 || done != 7 || head[0] != 0xFD ) {
        sys_close( handle );
        vm_error( E_BAD_FILENAME );
    }
    len = head[5] | (head[6] << 8);
    data = qs_try_make( NULL, len, &ok );
    if ( !ok ) {
        sys_close( handle );
        vm_error( E_OUT_OF_MEMORY );
    }
    PUSH_STR( data );                           /* an error lets go of it */
    done = 0;
    if ( len > 0 ) {
        sys_read( handle, data->text, len, &done );
    }
    sys_close( handle );
    if ( given ) {
        lin = (uint32_t)def_seg * 16 + ((uint32_t)off & 0xFFFF);
    } else {
        lin = (uint32_t)(head[1] | (head[2] << 8)) * 16 + (uint32_t)(head[3] | (head[4] << 8));
    }
    run = run_at( lin, done, 1 );
    rc = 0;
    if ( run != NULL ) {
        REGION *r = region_at( lin );
        mem_cpy( run, data->text, done );
        if ( r == NULL ) {
            screen13_changed( lin, done );     /* (run_at's A000) */
        } else if ( r->slot != NULL ) {
            file_field_changed( r->slot );
        }
    } else {
        for ( i = 0; i < done && rc == 0; i++ ) {
            rc = mem_write( lin + i, (uint8_t)data->text[i] );
        }
    }
    if ( rc != 0 ) {
        vm_error( rc );
    }
    qs_release( POP_STR() );
}

/* ------------------------------------------------------------------ */
/* CALL ABSOLUTE                                                       */
/* ------------------------------------------------------------------ */

/*
 * The machine code is entered as QBasic enters it: a far call to the
 * offset in the DEF SEG segment, with DS, ES and SS on DGROUP and on the
 * stack each argument's offset in DGROUP, the first one pushed first.
 * The code ends with a far return that takes its arguments off.
 *
 * AN ARGUMENT IS A VARIABLE'S OWN BYTES where the variable is in DGROUP
 * (address_of says), so what the code stores there is stored in the
 * variable.  One that is not - an element of a numeric array, which has
 * a segment of its own - is copied into DGROUP for the call and copied
 * back after, which is what QBasic does with an array's element.  The
 * copies and the code's stack are one block, given a clear place in
 * DGROUP for the length of the call.
 */
#define ABS_STACK   1024        /* bytes of stack */

/* a clear place in DGROUP for "size" bytes - in the room, else where
   SADD's strings go - or 0 */
static uint32_t dgroup_fit( uint32_t size )
{
    uint32_t lin = room_fit( size ), low = sadd_low(), off;

    if ( lin != 0 || size > 0x10000UL - low ) {
        return lin;
    }
    for ( off = (0x10000UL - size) & ~15UL; off >= low; off -= 16 ) {
        lin = (uint32_t)DGROUP * 16 + off;
        if ( lin_clear( lin, size ) ) {
            return lin;
        }
    }
    return 0;
}

static void abs_done( void )
{
    int i;

    for ( i = 0; i < nregions; i++ ) {
        if ( regions[i].base == abs_work && regions[i].slot == NULL ) {
            region_drop( i );
            break;
        }
    }
    xfree( abs_work );
    abs_work = NULL;
}

void rtf_CALLABS( void )
{
    uint8_t *addr[ABS_MAXARGS];
    uint32_t size[ABS_MAXARGS], at[ABS_MAXARGS];
    uint8_t copied[ABS_MAXARGS];
    int32_t total = POP_L(), start;
    uint32_t copies = 0, lin, base, off, top;
    uint16_t seg;
    CPU86 cpu;
    int count, i, rc;

    if ( total <= 0 || total > ABS_MAXARGS + 1 ) {
        vm_error( E_ADVANCED );                 /* (a program made into an .EXE before machine code ran) */
    }
    count = (int)total - 1;
    start = POP_L();
    for ( i = count; i-- > 0; ) {
        size[i] = (uint32_t)POP_L();
        addr[i] = (uint8_t *)POP_A();
    }
    if ( start < -32768L || start > 65535L ) {
        vm_error( E_OVERFLOW );                 /* an offset is a word */
    }
    if ( abs_work != NULL ) {
        abs_done();                             /* the last call never came back: Ctrl+Break */
    }
    for ( i = 0; i < count; i++ ) {
        int is_string = (size[i] & ABS_STRING) != 0;
        size[i] &= 0xFFFFUL;
        register_array_of( addr[i] );
        address_of( addr[i], &seg, &off );
        copied[i] = (uint8_t)(seg != DGROUP || off + size[i] > 0x10000UL);
        at[i] = off;
        if ( copied[i] ) {
            if ( is_string ) {
                vm_error( E_OUT_OF_MEMORY );    /* a descriptor has no meaning as a copy */
            }
            copies += (size[i] + 1) & ~1UL;
        }
    }
    abs_work = (uint8_t *)try_alloc( ABS_STACK + copies );
    lin = abs_work != NULL ? dgroup_fit( ABS_STACK + copies ) : 0;
    if ( lin == 0 ) {
        xfree( abs_work );
        abs_work = NULL;
        vm_error( E_OUT_OF_MEMORY );
    }
    region_for( abs_work, ABS_STACK + copies, lin, NULL, 0 );
    base = lin - (uint32_t)DGROUP * 16;
    top = ABS_STACK;
    copies = 0;
    for ( i = 0; i < count; i++ ) {
        if ( copied[i] ) {
            at[i] = base + ABS_STACK + copies;
            mem_cpy( abs_work + ABS_STACK + copies, addr[i], size[i] );
            copies += (size[i] + 1) & ~1UL;
        }
        top -= 2;
        abs_work[top] = (uint8_t)at[i];
        abs_work[top + 1] = (uint8_t)(at[i] >> 8);
    }
    top -= 4;
    abs_work[top] = (uint8_t)CPU_STOP_OFF;
    abs_work[top + 1] = (uint8_t)(CPU_STOP_OFF >> 8);
    abs_work[top + 2] = (uint8_t)CPU_STOP_SEG;
    abs_work[top + 3] = (uint8_t)(CPU_STOP_SEG >> 8);
    mem_set( &cpu, 0, sizeof( cpu ) );
    cpu.seg[S_ES] = cpu.seg[S_SS] = cpu.seg[S_DS] = DGROUP;
    cpu.seg[S_CS] = def_seg;
    cpu.ip = (uint16_t)start;
    cpu.reg[R_SP] = (uint16_t)(base + top);
    cpu.flags = CPU_FLAGS;
    rc = cpu86_run( &cpu );
    if ( rc == 0 ) {
        copies = 0;
        for ( i = 0; i < count; i++ ) {
            if ( copied[i] ) {
                mem_cpy( addr[i], abs_work + ABS_STACK + copies, size[i] );
                copies += (size[i] + 1) & ~1UL;
            }
        }
    }
    abs_done();
    if ( rc != 0 ) {
        vm_error( rc );
    }
}

/* the megabyte as the machine code finds it: PEEK's and POKE's */
int mach_peek( uint32_t lin )
{
    return mem_read( lin );
}

int mach_poke( uint32_t lin, int val )
{
    return mem_write( lin, val );
}

/* a byte of the code itself.  Only the program's own memory is run:
   nothing else in this megabyte is real, and the ROM's code would want
   the hardware (-2). */
int mach_code( uint32_t lin )
{
    REGION *r = region_at( lin );

    return r != NULL ? region_read( r, lin ) : -2;
}

/* an interrupt the code calls: the mouse driver's; a divide error is
   the processor's own */
int mach_int( unsigned int vector, CPU86 *cpu )
{
    switch ( vector ) {
    case 0x00: return E_DIV_ZERO;
    case 0x33: return mou_int33( cpu );
    }
    return E_ADVANCED;
}

/* code that runs long: the keys are looked at - Ctrl+Break stops the
   program from there - the music plays on, and what the code has drawn
   is shown, as between BASIC's statements */
void mach_breathe( void )
{
    static uint32_t last_flush;
    uint32_t now;

    con_poll_keys();
    snd_service();
    now = sys_hundredths();
    if ( now - last_flush >= 5 || now < last_flush ) {
        last_flush = now;
        con_flush();
    }
}

/* ------------------------------------------------------------------ */
/* ports                                                               */
/* ------------------------------------------------------------------ */

static int     dac_read_index, dac_write_index, dac_part;
static uint8_t dac_value[3];

void gfx_dac_write( int index, const uint8_t *rgb );
void gfx_dac_read( int index, uint8_t *rgb );

static int port_read( uint32_t port )
{
    uint8_t rgb[3];
    int v;

    switch ( port ) {
    case 0x60:
        con_poll_keys();
        return con_last_scan();
    case 0x64:
        con_poll_keys();
        return con_key_waiting() ? 0x1D : 0x1C;
    case 0x92:
        return 0x02;
    case 0x3C9:
        gfx_dac_read( dac_read_index, rgb );
        v = rgb[dac_part];
        if ( ++dac_part == 3 ) {
            dac_part = 0;
            dac_read_index = (dac_read_index + 1) & 255;
        }
        return v;
    case 0x3DA:
        gfx_flush();                            /* a wait for the retrace: show the picture */
        break;
    }
    return (int)(port_in( port ) & 0xFF);
}

static void port_write( uint32_t port, int val )
{
    switch ( port ) {
    case 0x60:
    case 0x64:
    case 0x92:
        return;                                 /* the keyboard controller and A20 are not the program's */
    case 0x3C7:
        dac_read_index = val;
        dac_part = 0;
        return;
    case 0x3C8:
        dac_write_index = val;
        dac_part = 0;
        return;
    case 0x3C9:
        dac_value[dac_part++] = (uint8_t)(val & 63);
        if ( dac_part == 3 ) {
            gfx_dac_write( dac_write_index, dac_value );
            dac_part = 0;
            dac_write_index = (dac_write_index + 1) & 255;
        }
        return;
    }
    port_out( port, (uint32_t)val );
}

void rtf_INP( void )
{
    int32_t port = POP_L();

    if ( port < 0 || port > 65535L ) {
        vm_error( E_ILLEGAL_CALL );
    }
    PUSH_L( port_read( (uint32_t)port ) );
}

void rtf_OUT( void )
{
    int32_t val = POP_L(), port = POP_L();

    if ( port < 0 || port > 65535L || val < 0 || val > 255 ) {
        vm_error( E_ILLEGAL_CALL );
    }
    port_write( (uint32_t)port, (int)val );
}

/* machine code's IN and OUT: the same ports, a byte at a time */
int mach_port_in( uint32_t port )
{
    return port_read( port );
}

void mach_port_out( uint32_t port, int val )
{
    port_write( port, val );
}

/* WAIT port, and [, xor]: until (INP(port) XOR xor) AND and is not 0 */
void rtf_WAIT( void )
{
    int32_t xorv = POP_L(), andv = POP_L(), port = POP_L();
    unsigned int count = 0;

    if ( port < 0 || port > 65535L || andv < 0 || andv > 255 || xorv < 0 || xorv > 255 ) {
        vm_error( E_ILLEGAL_CALL );
    }
    for ( ;; ) {
        if ( ((port_read( (uint32_t)port ) ^ (int)xorv) & (int)andv) != 0 ) {
            return;
        }
        if ( (++count & 255) == 0 ) {
            con_poll_keys();
            snd_service();
        }
    }
}
