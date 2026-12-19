/*
 * DIRS.C - a directory put in order: its deleted entries squeezed out,
 * and, when a sort was asked for, its files sorted.
 *
 * A DIRECTORY IS ARRANGED IN MEMORY, and written by whoever asked: in
 * its new place when it is being moved (MOVE.C), where it is when it is
 * not.  It is arranged only at the moment it is about to be written
 * whole - until then the copy in memory is what is on the disk, and a
 * single entry of it can be changed and its sector written (which is
 * what moving a file does to the directory the file is in).
 *
 * A LONG NAME GOES WITH THE ENTRY IT IS IN FRONT OF.  The entries of a
 * long name and the 8.3 entry after them are one group, and a group is
 * moved whole.  Long name entries in front of a deleted entry, or of
 * nothing, belonged to something that is gone and go with it.  Nothing
 * here works out whether a long name is the right one for its entry:
 * what was next to what stays next to it.
 *
 * WHAT STAYS AT THE TOP: "." and "..", then the volume label and
 * anything that is never moved (the boot files have always been found
 * by some loader or other "first in the root"), in the order they were
 * in.  Everything else follows - directories among the files, as in
 * MS-DOS's DEFRAG - sorted by the 8.3 name, the extension, the date and
 * time or the size.  Equal keys are told apart by name, and equal names
 * by where they were.
 *
 * SQUEEZING ONLY MOVES ENTRIES TOWARDS THE FRONT, so a directory that
 * is squeezed and not sorted can be written where it lies, first sector
 * to last, and be whole at every moment: an entry is in the part
 * already written, or still in the part not yet, or for a moment in
 * both - never in neither.  Sorting moves entries both ways and has no
 * such order; OPTIM.C writes a sorted directory somewhere else and
 * changes over to it, and where it has to stay where it is (a root
 * always) MOVE.C writes it in an order of its own (dir_rewrite).  When
 * no such order exists, the sort is given up (dir_unsort) and the
 * directory is only squeezed.
 */
#include "defrag.h"

typedef struct {
    unsigned int first;         /* the first entry: of the long name, or
                                   the 8.3 entry itself */
    unsigned int count;         /* entries: the long name's and the 8.3 one */
    unsigned int node;          /* N_NONE: a volume label, a "." */
    unsigned int klass;         /* 0 ".", 1 "..", 2 kept at the top, 3 the rest */
} GROUP;

ARRANGED arranged;

static GROUP       *groups;
static unsigned int ngroups, group_cap;
static const uint8_t *sort_data; /* the directory being sorted */
static int          sort_by;

static void group_add( unsigned int first, unsigned int count, unsigned int node, unsigned int klass )
{
    GROUP *grown;

    if ( ngroups == group_cap ) {
        group_cap = group_cap ? group_cap * 2 : 256;
        grown = (GROUP *)xalloc( group_cap * sizeof( GROUP ) );
        if ( ngroups ) {
            mem_cpy( grown, groups, ngroups * sizeof( GROUP ) );
        }
        xfree( groups );
        groups = grown;
    }
    groups[ngroups].first = first;
    groups[ngroups].count = count;
    groups[ngroups].node = node;
    groups[ngroups].klass = klass;
    ngroups++;
}

/* the groups of a directory, in the order they lie; -> the entries in
   use before the end mark, deleted ones among them */
static unsigned int groups_of( unsigned int dirno )
{
    const DIRINFO *di = &dirs[dirno];
    const uint8_t *ent;
    unsigned int idx, node, start = 0, klass;
    int pending = 0;

    ngroups = 0;
    for ( idx = 0; idx < di->buf.nent; idx++ ) {
        ent = di->buf.data + idx * 32;
        if ( ent[0] == 0 ) {
            break;
        }
        if ( ent[0] == DEL_MARK ) {
            pending = 0;
            continue;
        }
        if ( IS_LFN( ent ) ) {
            if ( !pending ) {
                pending = 1;
                start = idx;
            }
            continue;
        }
        node = di->who[idx];
        if ( dirno != 0 && idx < 2 && ent[0] == '.' ) {
            klass = idx;
        } else if ( (ent[DE_ATTR] & A_VOLID) || node == N_NONE || (nodes[node].flags & NF_FIXED) ) {
            klass = 2;
        } else {
            klass = 3;
        }
        group_add( pending ? start : idx, pending ? idx - start + 1 : 1, node, klass );
        pending = 0;
    }
    return idx;
}

/* the 8.3 entry of a group */
static const uint8_t *group_ent( const GROUP *grp )
{
    return sort_data + (grp->first + grp->count - 1) * 32;
}

static int by_name( const uint8_t *lhs, const uint8_t *rhs )
{
    int diff = mem_cmp( lhs, rhs, 8 );

    return diff ? diff : mem_cmp( lhs + 8, rhs + 8, 3 );
}

static int key_cmp( uint32_t lhs, uint32_t rhs )
{
    return lhs < rhs ? -1 : lhs > rhs ? 1 : 0;
}

/* < 0: group "one" comes before group "two" */
static int group_cmp( unsigned int one, unsigned int two )
{
    const GROUP *lhs = &groups[one], *rhs = &groups[two];
    const uint8_t *lent, *rent;
    int diff = 0;

    if ( lhs->klass != rhs->klass ) {
        return lhs->klass < rhs->klass ? -1 : 1;
    }
    if ( lhs->klass == 3 ) {
        lent = group_ent( lhs );
        rent = group_ent( rhs );
        switch ( sort_by ) {
        case SORT_NAME:
            diff = by_name( lent, rent );
            break;
        case SORT_EXT:
            diff = mem_cmp( lent + 8, rent + 8, 3 );
            break;
        case SORT_DATE:
            diff = key_cmp( RD16( lent + DE_DATE ), RD16( rent + DE_DATE ) );
            if ( diff == 0 ) {
                diff = key_cmp( RD16( lent + DE_TIME ), RD16( rent + DE_TIME ) );
            }
            break;
        case SORT_SIZE:
            diff = key_cmp( RD32( lent + DE_SIZE ), RD32( rent + DE_SIZE ) );
            break;
        }
        if ( opt.descending ) {
            diff = -diff;
        }
        if ( diff == 0 ) {
            diff = by_name( lent, rent );
        }
    }
    return diff ? diff : key_cmp( one, two );
}

/* A merge sort, so that what compares equal keeps its order: "cmp( a,
   b ) <= 0" lets "a" go first. */
void sort_index( unsigned int *items, unsigned int count, int (*cmp)( unsigned int, unsigned int ) )
{
    unsigned int *from = items, *into, *swap, width, lo, mid, hi, left, right, out;

    if ( count < 2 ) {
        return;
    }
    into = (unsigned int *)xalloc( count * sizeof( unsigned int ) );
    for ( width = 1; width < count; width *= 2 ) {
        for ( lo = 0; lo < count; lo += 2 * width ) {
            mid = lo + width < count ? lo + width : count;
            hi = lo + 2 * width < count ? lo + 2 * width : count;
            left = lo;
            right = mid;
            for ( out = lo; out < hi; out++ ) {
                if ( left < mid && (right >= hi || cmp( from[left], from[right] ) <= 0) ) {
                    into[out] = from[left++];
                } else {
                    into[out] = from[right++];
                }
            }
        }
        swap = from;
        from = into;
        into = swap;
    }
    if ( from != items ) {                      /* an odd number of passes */
        mem_cpy( items, from, count * sizeof( unsigned int ) );
        into = from;
    }
    xfree( into );
}

/* the groups' numbers in the order they are to be in: as they lie, or
   sorted */
static unsigned int *order_of( unsigned int dirno, int sort )
{
    unsigned int *order, index;

    order = (unsigned int *)xalloc( (ngroups ? ngroups : 1) * sizeof( unsigned int ) );
    for ( index = 0; index < ngroups; index++ ) {
        order[index] = index;
    }
    if ( sort != SORT_NONE ) {
        sort_data = dirs[dirno].buf.data;
        sort_by = sort;
        sort_index( order, ngroups, group_cmp );
    }
    return order;
}

/* The files and directories of a directory in the order arranging it
   would put them, without arranging it: where things are to go is
   worked out before anything is written. */
void dir_children( unsigned int dirno, int sort, U32LIST *out )
{
    unsigned int *order, index;

    groups_of( dirno );
    order = order_of( dirno, sort );
    for ( index = 0; index < ngroups; index++ ) {
        if ( groups[order[index]].node != N_NONE ) {
            list_add( out, groups[order[index]].node );
        }
    }
    xfree( order );
}

/* Arrange the copy in memory.  1 = it is not what is on the disk any
   more, and is held whole: every sector of it, those past the new end
   mark cleared, to be written. */
static int arrange( unsigned int dirno, int sort )
{
    DIRINFO *di = &dirs[dirno];
    /* the root goes out in whole sectors, and its entries need not fill
       the last one */
    unsigned int bytes = di->buf.fixed_root ? vol.root_secs * vol.bps : di->buf.cap * 32;
    unsigned int end, at = 0, index, part, *order, *who, *from;
    const GROUP *grp;
    uint8_t *image;
    int changed;

    end = groups_of( dirno );
    order = order_of( dirno, sort );
    image = (uint8_t *)xzalloc( bytes ? bytes : 32 );
    who = (unsigned int *)xzalloc( (di->buf.cap ? di->buf.cap : 1) * sizeof( unsigned int ) );
    from = (unsigned int *)xalloc( (end ? end : 1) * sizeof( unsigned int ) );
    for ( index = 0; index < ngroups; index++ ) {
        grp = &groups[order[index]];
        mem_cpy( image + at * 32, di->buf.data + grp->first * 32, grp->count * 32 );
        who[at + grp->count - 1] = grp->node;
        for ( part = 0; part < grp->count; part++ ) {
            from[at + part] = grp->first + part;
        }
        at += grp->count;
    }
    xfree( order );
    /* what lies past the end mark was nobody's and is not compared */
    changed = at != end || mem_cmp( image, di->buf.data, end * 32 ) != 0;
    if ( !changed ) {
        xfree( image );
        xfree( who );
        xfree( from );
        return 0;
    }
    /* the directory as it was is kept until the next one is arranged:
       whoever writes this one where it lies needs both (MOVE.C), and
       where each entry was */
    xfree( arranged.old );
    xfree( arranged.from );
    arranged.old = di->buf.data;
    arranged.old_nent = di->buf.nent;
    arranged.from = from;
    arranged.dirno = dirno;
    arranged.sorted = sort != SORT_NONE;
    arranged.old_end = end;
    arranged.new_end = at;
    di->buf.data = image;
    di->buf.nent = di->buf.cap;
    xfree( di->who );
    di->who = who;
    for ( index = 0; index < di->buf.nent; index++ ) {
        if ( who[index] != N_NONE ) {
            nodes[who[index]].ent = index;
        }
    }
    di->dead = 0;
    return 1;
}

int dir_arrange( unsigned int dirno, int sort )
{
    return arrange( dirno, sort );
}

/* The sort of the directory just arranged is given up, before anything
   of it is written: the directory is put back as it was - its entries,
   and who is in which - and arranged again with no sort.  1 = squeezing
   still changes it. */
int dir_unsort( unsigned int dirno )
{
    DIRINFO *di = &dirs[dirno];
    unsigned int *who, index;

    if ( arranged.old == NULL || arranged.dirno != dirno ) {
        return 0;
    }
    who = (unsigned int *)xzalloc( (arranged.old_nent ? arranged.old_nent : 1) * sizeof( unsigned int ) );
    for ( index = 0; index < arranged.new_end; index++ ) {
        who[arranged.from[index]] = di->who[index];
    }
    xfree( di->buf.data );
    di->buf.data = arranged.old;
    di->buf.nent = arranged.old_nent;
    arranged.old = NULL;
    xfree( arranged.from );
    arranged.from = NULL;
    xfree( di->who );
    di->who = who;
    for ( index = 0; index < di->buf.nent; index++ ) {
        if ( who[index] != N_NONE ) {
            nodes[who[index]].ent = index;
        }
    }
    return arrange( dirno, SORT_NONE );
}

/* who[] the length of what a directory holds now, which was "had"
   entries: grown with nobody in the new ones, or cut */
static void who_fit( DIRINFO *di, unsigned int had )
{
    unsigned int *who, keep = had < di->buf.nent ? had : di->buf.nent;

    if ( had == di->buf.nent ) {
        return;
    }
    if ( had < di->buf.nent ) {
        who = (unsigned int *)xzalloc( di->buf.nent * sizeof( unsigned int ) );
    } else {
        who = (unsigned int *)try_alloc( (keep ? keep : 1) * sizeof( unsigned int ) );
        if ( who == NULL ) {
            return;                     /* the longer one does as well */
        }
    }
    mem_cpy( who, di->who, keep * sizeof( unsigned int ) );
    xfree( di->who );
    di->who = who;
}

uint32_t dir_whole( unsigned int dirno )
{
    DIRINFO *di = &dirs[dirno];
    unsigned int had = di->buf.nent;
    uint32_t bad = dir_load_rest( &di->buf );

    who_fit( di, had );
    return bad;
}

void dir_live( unsigned int dirno )
{
    DIRINFO *di = &dirs[dirno];
    unsigned int had = di->buf.nent;

    dir_drop_rest( &di->buf );
    who_fit( di, had );
}

/* What arranged.old lacks is read from the disk, which has the
   directory as it was until a sector of the new one is written. */
uint32_t dir_old_whole( void )
{
    DIRBUF *dir;
    uint8_t *old;
    uint32_t bad;

    if ( arranged.old == NULL ) {
        return 0;
    }
    dir = &dirs[arranged.dirno].buf;
    if ( arranged.old_nent >= dir->cap ) {
        return 0;
    }
    old = (uint8_t *)xalloc( dir->cap * 32 );
    mem_cpy( old, arranged.old, arranged.old_nent * 32 );
    bad = dir_read_rest( dir, arranged.old_nent / (vol.bps / 32), old );
    if ( bad != 0 ) {
        xfree( old );
        return bad;
    }
    xfree( arranged.old );
    arranged.old = old;
    arranged.old_nent = dir->cap;
    return 0;
}

/* the drive is being let go: nothing is remembered of its directories */
void dir_forget( void )
{
    xfree( arranged.old );
    xfree( arranged.from );
    mem_set( &arranged, 0, sizeof( arranged ) );
    arranged.dirno = 0xFFFFFFFFul;
}
