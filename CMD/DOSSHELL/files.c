/*
 * FILES.C - the files of a directory, or of a whole drive.
 *
 * A LIST IS READ WHEN IT IS WANTED: one directory's files for the
 * ordinary views, every directory's for All Files and for a search of
 * the whole disk - a walk down the tree TREE.C already has, so no
 * directory is looked for twice.  Directories themselves are not
 * listed; the tree is where those are.
 *
 * WHICH FILES AND IN WHAT ORDER is the File Display Options dialog's
 * business: a name with wildcards that a file must match, whether
 * hidden and system files show, and the key they are sorted by.
 */
#include "shell.h"

static FINDREC rec;

/* ------------------------------------------------------------------ */
/* sizes past four gigabytes: kilobytes, and the bytes left over       */
/* ------------------------------------------------------------------ */

void big_add( BIGSIZE *sum, uint32_t bytes )
{
    sum->kb += bytes >> 10;
    sum->rest += bytes & 1023;
    sum->kb += sum->rest >> 10;
    sum->rest &= 1023;
}

/* in bytes while a 32-bit number holds them, in K after that */
char *big_fmt( const BIGSIZE *sum, char *buf )
{
    if ( sum->kb < 4000000UL ) {
        return fmt_num( sum->kb * 1024 + sum->rest, 0, buf );
    }
    fmt_num( sum->kb, 0, buf );
    str_catn( buf, "K", 20 );
    return buf;
}

/* ------------------------------------------------------------------ */
/* dates and times, the country's way                                  */
/* ------------------------------------------------------------------ */

void fmt_date( uint16_t date, char *buf )
{
    unsigned int part[3];
    char two[4];
    int index;
    unsigned int day = date & 31, month = (date >> 5) & 15, year = ((date >> 9) + 80) % 100;

    switch ( country.date_order ) {
    case 1:  part[0] = day;   part[1] = month; part[2] = year; break;
    case 2:  part[0] = year;  part[1] = month; part[2] = day;  break;
    default: part[0] = month; part[1] = day;   part[2] = year; break;
    }
    buf[0] = 0;
    for ( index = 0; index < 3; index++ ) {
        str_catn( buf, fmt_dec2( part[index], two ), 12 );
        if ( index < 2 ) {
            two[0] = country.date_sep;
            two[1] = 0;
            str_catn( buf, two, 12 );
        }
    }
}

void fmt_time( uint16_t time, char *buf )
{
    unsigned int hour = time >> 11, minute = (time >> 5) & 63;
    char two[4];
    int pm = hour >= 12;

    if ( !country.clock24 ) {
        hour %= 12;
        if ( hour == 0 ) {
            hour = 12;
        }
    }
    fmt_dec( hour, 2, buf );
    two[0] = country.time_sep;
    two[1] = 0;
    str_catn( buf, two, 12 );
    str_catn( buf, fmt_dec2( minute, two ), 12 );
    if ( !country.clock24 ) {
        str_catn( buf, pm ? "p" : "a", 12 );
    }
}

/* ------------------------------------------------------------------ */
/* a list                                                              */
/* ------------------------------------------------------------------ */

/* A LIST'S NAMES ARE KEPT IN BLOCKS OF THEIR OWN, 4K each, one name
   after another: an allocation for some three hundred names, and the
   list let go of with a free a block.  A heap block a name cost 24 bytes
   for an 8.3 name, and freeing them in the sorted order walked the
   heap's free list from its start each time - 33 million steps for
   20,000 names. */
struct NBLOCK {
    NBLOCK      *next;
    unsigned int used;          /* bytes of names after this header */
};

#define NAME_BLOCK      4096u   /* the header included */

static unsigned int reads;      /* lists read so far: FLIST.serial */

/* a copy of "name" in the list's blocks, or NULL when there is no
   memory for another block */
static char *name_keep( FLIST *list, const char *name )
{
    unsigned int len = str_len( name ) + 1;
    NBLOCK *block = list->names;
    char *copy;

    if ( len > NAME_BLOCK - sizeof( NBLOCK ) ) {
        return NULL;                    /* never: a name is 259 at most */
    }
    if ( block == NULL || block->used + len > NAME_BLOCK - sizeof( NBLOCK ) ) {
        block = (NBLOCK *)try_alloc( NAME_BLOCK );
        if ( block == NULL ) {
            return NULL;
        }
        block->next = list->names;
        block->used = 0;
        list->names = block;
    }
    copy = (char *)(block + 1) + block->used;
    mem_cpy( copy, name, len );
    block->used += len;
    return copy;
}

void flist_free( FLIST *list )
{
    NBLOCK *block, *next;

    for ( block = list->names; block != NULL; block = next ) {
        next = block->next;
        xfree( block );
    }
    xfree( list->ent );
    mem_set( list, 0, sizeof( *list ) );
}

static int flist_add( FLIST *list, int dir )
{
    FENT *bigger, *ent;
    char *name;
    unsigned int cap;

    if ( list->count == list->cap ) {
        cap = (unsigned int)list->cap;
        bigger = (FENT *)vec_grow( list->ent, (unsigned int)list->count, &cap, sizeof( FENT ), 128 );
        if ( bigger == NULL ) {
            return 0;
        }
        list->ent = bigger;
        list->cap = (int)cap;
    }
    name = name_keep( list, rec.name );
    if ( name == NULL ) {
        return 0;
    }
    ent = &list->ent[list->count];
    ent->name = name;
    ent->ext = (uint16_t)(path_ext( name ) - name);
    ent->size = rec.size;
    ent->date = rec.date;
    ent->time = rec.time;
    ent->attr = rec.attr;
    ent->sel = 0;
    ent->dir = dir;
    ent->order = (unsigned int)list->count;
    list->count++;
    big_add( &list->total, rec.size );
    return 1;
}

/* one directory's files onto the end of the list: 0, a DOS error, or
   -1 for no memory */
static int read_into( FLIST *list, DTREE *tree, int node, const char *filter )
{
    char path[PATH_MAX + 8];
    uint32_t handle;
    int rc;
    uint16_t attrs = (uint16_t)(ATTR_READONLY | ATTR_ARCHIVE
                                | (opt.show_hidden ? ATTR_HIDDEN | ATTR_SYSTEM : 0));

    tree_path( tree, node, path );
    if ( !path_join( path, path, "*.*", sizeof( path ) ) ) {
        return 0;
    }
    rc = sys_find_first( path, attrs, &rec, &handle );
    if ( rc ) {
        return rc == ERR_NOMORE || rc == ERR_NOFILE ? 0 : rc;
    }
    do {
        if ( rec.attr & (ATTR_DIR | ATTR_VOLUME) ) {
            continue;
        }
        if ( !wild_match( filter, rec.name ) && !wild_match( filter, rec.alias ) ) {
            continue;
        }
        if ( !flist_add( list, node ) ) {
            sys_find_close( handle );
            return -1;
        }
    } while ( sys_find_next( handle, &rec ) == 0 );
    sys_find_close( handle );
    return 0;
}

int flist_read_dir( FLIST *list, DTREE *tree, int node, const char *filter )
{
    int rc;

    flist_free( list );
    list->serial = ++reads;
    sys_crit_seen();
    rc = read_into( list, tree, node, filter );
    if ( sys_crit_seen() && rc == 0 ) {
        rc = ERR_NOTREADY;
    }
    flist_sort( list );
    return rc;
}

/* every directory from "from_node" down - the whole drive when that is
   the root */
int flist_read_all( FLIST *list, DTREE *tree, const char *filter, int from_node )
{
    int index, rc = 0, depth = tree->node[from_node].depth;
    char line[48], num[16];

    flist_free( list );
    list->serial = ++reads;
    sys_crit_seen();
    for ( index = from_node; index < tree->count && rc == 0; index++ ) {
        if ( index > from_node && tree->node[index].depth <= depth ) {
            break;
        }
        rc = read_into( list, tree, index, filter );
        str_cpy( line, "Files read: " );
        str_catn( line, fmt_num( (unsigned int)list->count, 0, num ), sizeof( line ) );
        busy_tick( "Reading disk information...", line );
    }
    busy_flush();                       /* the count left standing is the last */
    if ( sys_crit_seen() && rc == 0 ) {
        rc = ERR_NOTREADY;
    }
    flist_sort( list );
    return rc;
}

/* ------------------------------------------------------------------ */
/* order                                                               */
/* ------------------------------------------------------------------ */

static int compare( const FENT *lhs, const FENT *rhs )
{
    int diff = 0;

    switch ( opt.sort_key ) {
    case SORT_EXT:
        diff = str_icmp( lhs->name + lhs->ext, rhs->name + rhs->ext );
        break;
    case SORT_DATE:
        diff = lhs->date != rhs->date ? (lhs->date < rhs->date ? -1 : 1)
               : lhs->time != rhs->time ? (lhs->time < rhs->time ? -1 : 1) : 0;
        break;
    case SORT_SIZE:
        diff = lhs->size != rhs->size ? (lhs->size < rhs->size ? -1 : 1) : 0;
        break;
    case SORT_DISK:
        diff = lhs->order < rhs->order ? -1 : 1;
        break;
    }
    if ( diff == 0 ) {
        diff = str_icmp( lhs->name, rhs->name );
    }
    if ( diff == 0 ) {
        diff = lhs->order < rhs->order ? -1 : lhs->order > rhs->order;
    }
    return opt.sort_desc ? -diff : diff;
}

/* SHELL SORT'S GAPS ARE CIURA'S, 1 to 701, and on by 2.25 times: a
   fifth fewer compares and moves than halving the count each time.
   Every compare ends on something no two entries share, so the order
   is the same whatever the gaps. */
const int sort_gaps[] = { 1, 4, 10, 23, 57, 132, 301, 701, 1577, 3548, 7983, 17961,
                          40412, 90927, 204585, 460316, 1035711 };

int sort_gap_top( int count )
{
    int top = 0;

    while ( top + 1 < (int)(sizeof( sort_gaps ) / sizeof( sort_gaps[0] ))
            && sort_gaps[top + 1] < count ) {
        top++;
    }
    return top;
}

void flist_sort( FLIST *list )
{
    int gap, step, index, at;
    FENT held;

    for ( step = sort_gap_top( list->count ); step >= 0; step-- ) {
        gap = sort_gaps[step];
        for ( index = gap; index < list->count; index++ ) {
            held = list->ent[index];
            for ( at = index; at >= gap && compare( &list->ent[at - gap], &held ) > 0; at -= gap ) {
                list->ent[at] = list->ent[at - gap];
            }
            list->ent[at] = held;
        }
    }
}

void flist_count( FLIST *list )
{
    int index;

    list->nsel = 0;
    list->selected.kb = list->selected.rest = 0;
    for ( index = 0; index < list->count; index++ ) {
        if ( list->ent[index].sel ) {
            list->nsel++;
            big_add( &list->selected, list->ent[index].size );
        }
    }
}

void flist_path( DTREE *tree, const FENT *ent, char *buf )
{
    tree_path( tree, ent->dir, buf );
    path_join( buf, buf, ent->name, PATH_MAX );
}
