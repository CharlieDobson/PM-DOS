/*
 * MOVE.C - clusters moved from one place on a drive to another.  The
 * only code in DEFRAG that changes a disk.
 *
 * A MOVE IS FOUR WRITES, IN AN ORDER THAT CAN BE STOPPED ANYWHERE.  A
 * drive being optimized is a drive on which a power cut is a matter of
 * time, so each step leaves every file whole:
 *
 *   1  the data, into clusters the FAT calls free.  Stopped here,
 *      nothing has happened.
 *   2  the FAT entries of the new clusters: a chain, ending where the
 *      old clusters' chain went on.  Stopped here, the new clusters
 *      are in use by nobody - lost clusters, which ScanDisk frees.
 *   3  the one link that pointed at the old clusters: the FAT entry of
 *      the cluster before them, or the directory entry when they were
 *      the file's first.  Stopped here, the file is its new clusters
 *      and it is the old ones nobody uses.
 *   4  the FAT entries of the old clusters, freed.
 *
 * There is no moment at which a file's chain leads into a free cluster
 * or stops short, which are the two ways of losing what is in it.
 * Every step is on the disk, in every copy of the FAT, before the next
 * begins (fat_commit).
 *
 * A DIRECTORY'S FIRST CLUSTER is named in three kinds of place: its
 * entry in the directory it is in, its own "." and the ".." of every
 * directory inside it.  The first is the link of step 3.  The "." goes
 * out with the data in step 1, already changed.  The ".." entries are
 * written after step 3 and before step 4: a ".." that names the old
 * cluster for a moment is wrong in a way nothing follows, since DOS
 * finds a parent by its path.
 *
 * A DIRECTORY ARRANGED WHERE IT LIES - a root always - is written in an
 * order that keeps the same promise for its entries: squeezed, first
 * sector to last (DIRS.C); sorted, twice over or in steps (dir_rewrite,
 * at the end of this file); and when neither can be done, not sorted.
 *
 * WHAT IS IN MEMORY IS KEPT AS THE DISK IS: own[] and prev[], each
 * node's first cluster, and for a directory its list of clusters and
 * the entries themselves.
 *
 * A WRITE THAT FAILS ends the move at the step it belongs to, and the
 * run with it: every caller gives DFE_WRITE back, and MAIN.C stops.
 * Nothing of a later step is written, so the drive is left as a power
 * cut at that moment would leave it:
 *
 *   1  nothing has happened.
 *   2  the new clusters are made free again in memory, and the FAT is
 *      written once more when the drive is let go (MAIN.C:
 *      release_drive).  Whatever part of their chain stays on the disk
 *      is lost clusters.
 *   3  the file is its old clusters or its new ones, both whole - in
 *      one copy of the FAT the one and in another the other, if the
 *      copies were not all written - and the clusters it is not in are
 *      lost.  A directory's ".." entries may name its old first
 *      cluster, which is still there.
 *   4  the old clusters, or some of them, are lost clusters.
 *
 * After such a failure what is in memory is not put back as the disk
 * is: the run is over, and letting the drive go writes the FAT and
 * nothing else.
 *
 * A REQUEST TO STOP is looked for between moves (OPTIM.C), and in step
 * 1 between one transfer of SYS_MAX_XFER and the next.  A stop there
 * gives the move up: the clusters written are still free in the FAT,
 * nothing names them, and the drive is as it was before the move began.
 *
 * HOW MUCH ONE MOVE CARRIES is what the buffer holds.  Steps 2 to 4 are
 * paid once a move, so on FAT32, where files are large, the buffer is
 * the largest of 1MB, 512K, 256K and 128K that memory gives; FAT12 and
 * FAT16 drives keep 128K.  When memory runs short later in the run,
 * a buffer larger than 128K gives way to one of 128K (move_reclaim).
 */
#include "defrag.h"

#define MOVE_BYTES      (128u * 1024u)  /* what one move carries: on FAT32
                                           the least, elsewhere the most */
#define MOVE_BYTES_MAX  (1024u * 1024u) /* FAT32: the most, if memory gives it */

uint32_t move_error_clus;
unsigned int unsorted_dirs;

static uint8_t *xbuf;
static uint32_t xbuf_clus;      /* how many clusters it holds */
static int      xbuf_busy;      /* a move is using it: it stays */
static int      xbuf_small;     /* memory ran short: MOVE_BYTES from now on */
static uint32_t freed_low = 0xFFFFFFFFUL;  /* the lowest cluster a move freed */
static unsigned int step_xfers; /* transfers made so far in a move's step 1 */

/* MOVE_BYTES in clusters, at least one */
static uint32_t base_clus( void )
{
    uint32_t clus = MOVE_BYTES / vol.bpc;

    return clus ? clus : 1;
}

/* how many clusters one move may be of */
uint32_t move_limit( void )
{
    uint32_t bytes;

    if ( xbuf == NULL && vol.fattype == 32 && !xbuf_small ) {
        for ( bytes = MOVE_BYTES_MAX; xbuf == NULL && bytes > MOVE_BYTES; bytes /= 2 ) {
            xbuf_clus = bytes / vol.bpc;
            if ( xbuf_clus > base_clus() ) {
                xbuf = (uint8_t *)try_alloc( xbuf_clus * vol.bpc );
            }
        }
    }
    if ( xbuf == NULL ) {
        xbuf_clus = base_clus();
        xbuf = (uint8_t *)xalloc( xbuf_clus * vol.bpc );
    }
    return xbuf_clus;
}

/* A free stretch this long in front of a file's own later clusters is
   worth sliding the file into (OPTIM.C): half of MOVE_BYTES, whatever
   the buffer holds. */
uint32_t move_slide( void )
{
    return (base_clus() + 1) / 2;
}

/* Memory is short (MAIN.C: mem_reclaim).  A buffer larger than
   MOVE_BYTES gives way to one of MOVE_BYTES, taken first so that it is
   where the large one was - but never in the middle of a move, which is
   using it.  1 = memory was given back. */
int move_reclaim( void )
{
    if ( xbuf == NULL || xbuf_busy || xbuf_clus <= base_clus() ) {
        return 0;
    }
    xfree( xbuf );
    xbuf_small = 1;
    xbuf_clus = base_clus();
    xbuf = (uint8_t *)try_alloc( xbuf_clus * vol.bpc );
    if ( xbuf == NULL ) {
        xbuf_clus = 0;                  /* move_limit tries again */
    }
    return 1;
}

void move_done( void )
{
    xfree( xbuf );
    xbuf = NULL;
    xbuf_clus = 0;
    xbuf_small = 0;
}

/* the lowest cluster a move has freed since the last call, 0FFFFFFFFh if
   none: own[] gives a cluster up only in relink() */
uint32_t move_freed_low( void )
{
    uint32_t low = freed_low;

    freed_low = 0xFFFFFFFFUL;
    return low;
}

/* a node's clusters on the map as where it is going to stay (1), or not */
static void mark_placed( unsigned int node, int on )
{
    uint32_t clus;

    if ( on ) {
        nodes[node].flags |= NF_PLACED;
    } else {
        nodes[node].flags &= ~NF_PLACED;
    }
    for ( clus = nodes[node].first; CLUS_OK( clus ) && own[clus] == node; clus = fat_get( clus ) ) {
        map_count( clus, 0, 0, on ? 1 : -1 );
    }
}

/* a node is leaving its final place after all: the map is told.  1 =
   it was in it. */
static int unplace( unsigned int node )
{
    if ( !(nodes[node].flags & NF_PLACED) ) {
        return 0;
    }
    mark_placed( node, 0 );
    return 1;
}

/* the directory entry that names a node's first cluster, and its sector
   written */
static int link_entry( unsigned int node, uint32_t first )
{
    DIRBUF *dir = &dirs[nodes[nodes[node].parent].dir].buf;

    entry_set_first( dir->data + nodes[node].ent * 32, first );
    return dir_write_entry( dir, nodes[node].ent );
}

/* the ".." of every directory inside directory "dirno" */
static int link_children( unsigned int dirno, uint32_t first )
{
    const DIRINFO *di = &dirs[dirno];
    DIRBUF *sub;
    unsigned int idx, node;
    int bad = 0;

    for ( idx = 0; idx < di->buf.nent; idx++ ) {
        node = di->who[idx];
        if ( node == N_NONE || !(nodes[node].flags & NF_DIR) || nodes[node].nclus == 0 ) {
            continue;
        }
        sub = &dirs[nodes[node].dir].buf;
        entry_set_first( sub->data + 32, first );
        if ( dir_write_entry( sub, 1 ) != 0 ) {
            bad = 1;
        }
    }
    return bad ? -1 : 0;
}

/* a sector of the FAT or of a directory would not take a write: MAIN.C
   says so, without a cluster */
static int relink_failed( void )
{
    move_error_clus = 0;
    return DFE_WRITE;
}

/* steps 2 to 4, and the tables: "count" clusters of "node" that were
   src[] and followed "before" are dst.. now.  A step that cannot be
   written is the last one (A WRITE THAT FAILS, above). */
static int relink( unsigned int node, uint32_t before, const uint32_t *src, uint32_t count, uint32_t dst )
{
    uint32_t after = fat_get( src[count - 1] ), index;
    int rc = 0;

    for ( index = 0; index < count; index++ ) {
        fat_set( dst + index, index + 1 < count ? dst + index + 1 : after );
    }
    if ( fat_commit() != 0 ) {
        /* nothing links to them yet: free again, in every copy, when
           the drive is let go */
        for ( index = 0; index < count; index++ ) {
            fat_set( dst + index, 0 );
        }
        return relink_failed();
    }
    if ( before == 0 ) {
        if ( link_entry( node, dst ) != 0 ) {
            return relink_failed();
        }
        nodes[node].first = dst;
        if ( (nodes[node].flags & NF_DIR) && link_children( nodes[node].dir, dst ) != 0 ) {
            return relink_failed();
        }
    } else {
        fat_set( before, dst );
        if ( fat_commit() != 0 ) {
            return relink_failed();
        }
    }
    for ( index = 0; index < count; index++ ) {
        fat_set( src[index], 0 );
    }
    if ( fat_commit() != 0 ) {
        rc = relink_failed();
    }

    for ( index = 0; index < count; index++ ) {
        own[src[index]] = N_NONE;
        if ( src[index] < freed_low ) {
            freed_low = src[index];
        }
        prev[src[index]] = 0;
        map_count( src[index], -1, 0, 0 );
    }
    for ( index = 0; index < count; index++ ) {
        own[dst + index] = node;
        prev[dst + index] = index ? dst + index - 1 : before;
        map_count( dst + index, 1, 0, 0 );
    }
    if ( CLUS_OK( after ) ) {
        prev[after] = dst + count - 1;
    }
    return rc;
}

/* asked before each transfer of step 1: from the second on, is anyone
   asking to stop? */
static int step_look( void )
{
    return step_xfers++ != 0 && fe_stop_asked();
}

/* Step 1 ended by "rc" from xfer_secs at cluster "clus": a request to
   stop gives the move up, and the node goes back on the map as it was;
   anything else is DFE_READ or DFE_WRITE. */
static int step_ended( int rc, uint32_t clus, int fail, unsigned int node, int was_placed )
{
    if ( rc == XF_STOPPED ) {
        if ( was_placed ) {
            mark_placed( node, 1 );
        }
        fail = DFE_USER;
    } else {
        move_error_clus = clus;
    }
    fe_activity( ACT_IDLE, 0, 0 );
    return fail;
}

static int move_body( unsigned int node, uint32_t before, const uint32_t *src, uint32_t count, uint32_t dst )
{
    DIRBUF *dir = NULL;
    uint32_t     index, run;
    unsigned int at = 0;
    int          rc, was_placed = unplace( node );

    /* the data out of where it is, a run of neighbors at a time */
    step_xfers = 0;
    for ( index = 0; index < count; index += run ) {
        for ( run = 1; index + run < count && src[index + run] == src[index] + run; run++ ) {
        }
        fe_activity( ACT_READ, src[index], run );
        rc = xfer_secs( clus_lba( src[index] ), run * vol.spc, xbuf + index * vol.bpc, XF_READ, step_look );
        if ( rc != 0 ) {
            return step_ended( rc, src[index], DFE_READ, node, was_placed );
        }
    }
    if ( nodes[node].flags & NF_DIR ) {
        dir = &dirs[nodes[node].dir].buf;
        for ( at = 0; at < dir->clus.count && dir->clus.items[at] != src[0]; at++ ) {
        }
        if ( at + count > dir->clus.count ) {
            return DFE_INTERNAL;
        }
        if ( before == 0 ) {
            entry_set_first( xbuf, dst );           /* its "." */
        }
    }

    fe_activity( ACT_WRITE, dst, count );
    rc = xfer_secs( clus_lba( dst ), count * vol.spc, xbuf, WR_DATA, step_look );
    if ( rc != 0 ) {
        return step_ended( rc, dst, DFE_WRITE, node, was_placed );
    }
    if ( dir ) {
        if ( before == 0 ) {
            entry_set_first( dir->data, dst );
        }
        for ( index = 0; index < count; index++ ) {
            dir->clus.items[at + index] = dst + index;
        }
    }
    fe_activity( ACT_FAT, dst, count );
    rc = relink( node, before, src, count, dst );
    fe_activity( ACT_IDLE, 0, 0 );
    return rc;
}

/*
 * Move "count" clusters of "node" - src[], one after another in its
 * chain, the first of them following cluster "before" (0 = they start
 * the chain) - into the free clusters dst to dst+count-1.  No more than
 * move_limit() at a time.  The buffer is the move's until it is over.
 */
int move_run( unsigned int node, uint32_t before, const uint32_t *src, uint32_t count, uint32_t dst )
{
    int rc;

    move_limit();
    if ( count == 0 || count > xbuf_clus || node == N_NONE || (nodes[node].flags & NF_FIXED) ) {
        return DFE_INTERNAL;
    }
    xbuf_busy = 1;
    rc = move_body( node, before, src, count, dst );
    xbuf_busy = 0;
    return rc;
}

/*
 * A whole directory out of memory into the free clusters from dst on,
 * and changed over to.  This is how a directory that has been arranged
 * reaches the disk without ever being half one thing and half the
 * other: the old one is there until the new one is complete.
 */
int move_dir( unsigned int dirno, uint32_t dst )
{
    DIRINFO *di = &dirs[dirno];
    unsigned int node = di->node;
    uint32_t     count = di->buf.clus.count, old_first = nodes[node].first, index, bad;
    uint32_t *src;
    int rc;

    if ( count == 0 || node == N_ROOT || (nodes[node].flags & NF_FIXED) ) {
        return DFE_INTERNAL;
    }
    /* all of it goes, what lies past its end mark as it is */
    bad = dir_whole( dirno );
    if ( bad != 0 ) {
        move_error_clus = bad;
        return DFE_READ;
    }
    unplace( node );
    entry_set_first( di->buf.data, dst );
    fe_activity( ACT_WRITE, dst, count );
    if ( write_secs( clus_lba( dst ), count * vol.spc, di->buf.data, WR_DIR ) != 0 ) {
        entry_set_first( di->buf.data, old_first );
        move_error_clus = dst;
        fe_activity( ACT_IDLE, 0, 0 );
        return DFE_WRITE;
    }
    src = (uint32_t *)xalloc( count * sizeof( uint32_t ) );
    mem_cpy( src, di->buf.clus.items, count * sizeof( uint32_t ) );
    for ( index = 0; index < count; index++ ) {
        di->buf.clus.items[index] = dst + index;
    }
    fe_activity( ACT_FAT, dst, count );
    rc = relink( node, 0, src, count, dst );
    xfree( src );
    fe_activity( ACT_IDLE, 0, 0 );
    if ( rc == 0 ) {
        dir_live( dirno );
    }
    return rc;
}

/*
 * A SORTED directory written where it lies - which a root directory
 * always is, having nowhere else to be.  Sorting moves entries both
 * ways, so no one pass over the sectors is safe: an entry going from
 * the first sector to the last would be in neither for a while.  So
 * the directory is made to hold its entries TWICE before it holds them
 * differently:
 *
 *   1  the new order is written BEHIND the old entries, in the unused
 *      part of the directory, with deleted entries filling the old
 *      last sector up to it.  Last sector first: until the sector with
 *      the old end mark is written - the last write of this step, and
 *      one sector - a search still stops where it always did.
 *   2  the new order is written from the front.  Whatever a sector
 *      loses is still there behind, and the sector that holds the new
 *      end mark is the last one written.
 *   3  what is behind that end mark is cleared.
 *
 * Stopped anywhere, every entry is in the directory at least once.
 * It takes room for both, and without it (0 is the answer) the caller
 * goes on to the steps below.
 */
static int rewrite_twice( DIRBUF *dir, const uint8_t *old, unsigned int old_end, unsigned int new_end )
{
    unsigned int per = vol.bps / 32;
    unsigned int bytes = dir->fixed_root ? vol.root_secs * vol.bps : dir->nent * 32;
    unsigned int behind = (old_end + per - 1) / per * per;  /* where the copy starts */
    unsigned int first_sec = old_end / per, last_sec, head_secs, sec, idx;
    uint8_t *both;
    int bad = 0;

    if ( new_end == 0 || behind + new_end > dir->nent ) {
        return 0;
    }
    /* the sector the copy's own end mark is in goes out too, and first:
       what lies past the old end mark is not to be seen for a moment */
    last_sec = behind + new_end < dir->nent ? (behind + new_end) / per
                                            : (behind + new_end - 1) / per;
    head_secs = (new_end + per - 1) / per;
    both = (uint8_t *)xzalloc( bytes );
    mem_cpy( both, old, old_end * 32 );
    for ( idx = old_end; idx < behind; idx++ ) {
        both[idx * 32] = DEL_MARK;
    }
    mem_cpy( both + behind * 32, dir->data, new_end * 32 );
    for ( sec = last_sec + 1; sec > first_sec && !bad; sec-- ) {
        bad = dir_write_sec( dir, both, sec - 1 ) != 0;
    }
    xfree( both );
    for ( sec = 0; sec < head_secs && !bad; sec++ ) {
        bad = dir_write_sec( dir, dir->data, sec ) != 0;
    }
    for ( sec = head_secs; sec <= last_sec && !bad; sec++ ) {
        bad = dir_write_sec( dir, dir->data, sec ) != 0;
    }
    return bad ? -1 : 1;
}

/*
 * A SORTED DIRECTORY WITHOUT ROOM FOR TWO COPIES - a root more than
 * half full - is written in STEPS, front to back, and after every write
 * each entry is still in the directory whole, before the end mark.  (An
 * entry here is a long name's entries and the 8.3 entry after them,
 * which go together.)
 *
 *   A step writes the new order over as much of a sector as it can,
 *   from where the last step stopped.  An entry whose one kept copy the
 *   step would write over, and whose new place the step does not make
 *   whole, is first STASHED: copied further on, into room that holds
 *   nothing needed - deleted entries, a copy that has been kept
 *   somewhere else since, or the unused part past the end mark, which
 *   then moves on past the copy.  From then on the stash is its kept
 *   copy.  A stash lies past what the step writes, and is written
 *   before it: the stashes a step needs go out together, a sector each,
 *   and none of them is put where another one of them was kept - that
 *   room is used only once their writes are made - so that while they
 *   go out, the copies kept before them are all still on the disk.
 *
 *   A stash goes where it fits best, into the shortest run of free
 *   entries that holds it, so that the long runs are there for long
 *   names.  When no run is long enough though the free entries are
 *   there, apart, one-entry groups - which fit anywhere - are moved out
 *   of the way of one (steps_gather).  When there is still no room for
 *   the next entry in the way, the step stops short of it, where an
 *   entry of the new order starts.  When that entry is the first the
 *   step would write over, it is stashed anywhere past its own place -
 *   and only when there is no room for it even there is there no order
 *   at all.
 *
 *   Last, the step over the sector with the new end mark puts everything
 *   past it out of sight, and the sectors after that are cleared.
 *
 * So the room needed is room for one entry at a time: as many free
 * entries, deleted ones among them, as the longest entry that has to
 * move from one sector to another.  With none at all no order of writes
 * can sort the directory where it is - every write of a sector would
 * have to keep the same entries in it - and with fewer than a long name
 * in the way there is no room for a whole second copy of that name.
 * When the steps cannot be found the directory is NOT SORTED: dir_unsort()
 * leaves it squeezed only, the run goes on, and MAIN.C says so at the
 * end: in a box, and with /F or /U by the exit code (DFE_UNSORTED).
 *
 * The whole order is worked out in memory before a sector is written,
 * and then made the same way, so nothing reaches the disk unless every
 * step was found.  Each step is checked before it is written: every
 * kept copy in its sector whole, and the end mark after all of them.
 *
 * WHAT A STOP IN THE MIDDLE LEAVES: every entry whole at least once,
 * and some there twice - a stash or an old place, and the new place -
 * with the same name and the same first cluster, as in the rewrite
 * above.  What is left of a copy that is not kept is never left with
 * part of a long name in front of an entry: the pieces of a long name
 * that no kept copy has are deleted before any write leaves them in
 * front of another entry, or in front of their own with the rest of
 * the long name gone (steps_put).  A long name of the new order
 * that lies across the end of a sector is written in two steps, and in
 * between, the part written first stands in front of deleted entries:
 * the step clears where the rest goes before it begins (steps_clear) -
 * or, with no room for that, stops where the long name starts.  Only
 * when even that leaves it nothing to write does the part stand in front
 * of what the next sector holds, as in the rewrite above.
 */
#define NO_ROOM 0xFFFFFFFFu
#define FRESH   0xFFFFFFFFu     /* hold: a kept copy given up for a stash
                                   that is not written yet */

typedef struct {
    DIRBUF        *dir;
    const uint8_t *want;        /* the directory in its new order */
    uint8_t       *disk;        /* ...and as the disk has it, step by step */
    uint8_t       *ondisk;      /* ...and as it is on the disk now: "disk"
                                   without the stashes not yet written */
    unsigned int   per;         /* entries in a sector */
    unsigned int   secs;
    unsigned int   nent;        /* a fixed root's may end inside its last
                                   sector */
    unsigned int   end;         /* the end mark: nothing past it is seen */
    unsigned int   front;       /* the new order is written up to here */
    unsigned int   ngroups;
    unsigned int   done;        /* groups whole in their new place, in order */
    unsigned int  *start;       /* each group's first entry in the new order;
                                   start[ngroups] is the new end */
    unsigned int  *home;        /* each group's kept copy */
    unsigned int  *hold;        /* each entry: 1 + the group whose kept copy
                                   it is part of, 0 = none, or FRESH */
    uint8_t       *dirty;       /* each sector: stashed in, not written */
    unsigned int   lo, hi;      /* ...all of them in [lo, hi) */
    unsigned int  *freed;       /* the copies given up for stashes not yet */
    unsigned int  *freed_len;   /* written: where, and how many entries */
    unsigned int   nfreed;
    int            write;       /* 0 = only worked out */
} STEPS;

static unsigned int steps_count( const STEPS *st, unsigned int grp )
{
    return st->start[grp + 1] - st->start[grp];
}

/* the group whose kept copy entry "idx" is part of, 1 up; 0 = none */
static unsigned int steps_holder( const STEPS *st, unsigned int idx )
{
    return st->hold[idx] == FRESH ? 0 : st->hold[idx];
}

/* group "grp"'s kept copy is the one at "at" from now on.  "fresh": the
   one it leaves is still wanted on the disk until the stashes are
   written (steps_flush). */
static void steps_keep( STEPS *st, unsigned int grp, unsigned int at, int fresh )
{
    unsigned int count = steps_count( st, grp ), part;

    for ( part = 0; part < count; part++ ) {
        if ( st->hold[st->home[grp] + part] == grp + 1 ) {
            st->hold[st->home[grp] + part] = fresh ? FRESH : 0;
        }
    }
    if ( fresh ) {
        st->freed[st->nfreed] = st->home[grp];
        st->freed_len[st->nfreed++] = count;
    }
    st->home[grp] = at;
    for ( part = 0; part < count; part++ ) {
        st->hold[at + part] = grp + 1;
    }
}

/* entries "from" to "to" have been changed: where the end mark is now */
static void steps_end( STEPS *st, unsigned int from, unsigned int to )
{
    unsigned int idx;

    if ( from > st->end ) {
        return;
    }
    for ( idx = from; idx < to && idx < st->end; idx++ ) {
        if ( st->disk[idx * 32] == 0 ) {
            st->end = idx;
            return;
        }
    }
    while ( st->end < st->nent && st->disk[st->end * 32] != 0 ) {
        st->end++;
    }
}

/* Entry "idx" is a piece of a long name that no kept copy has - what is
   left of a copy given up - past the new order.  Nothing needs it, and
   it is never left in front of an 8.3 entry it is not part of. */
static int steps_loose( const STEPS *st, unsigned int idx )
{
    const uint8_t *ent = st->disk + idx * 32;

    return idx >= st->front && idx < st->nent && st->hold[idx] == 0 && ent[0] != 0 &&
           ent[0] != DEL_MARK && IS_LFN( ent );
}

/* entry "idx" of an image is a live piece of a long name */
static int steps_piece( const uint8_t *img, unsigned int idx )
{
    const uint8_t *ent = img + idx * 32;

    return ent[0] != 0 && ent[0] != DEL_MARK && IS_LFN( ent );
}

/* entry "idx" on the disk is a kept copy's, and written: what runs on
   from it is that copy's own */
static int steps_kept_there( const STEPS *st, unsigned int idx )
{
    return st->hold[idx] != 0 && mem_cmp( st->disk + idx * 32, st->ondisk + idx * 32, 32 ) == 0;
}

/* entries [from, to) of the image differ from the disk */
static int steps_changes( const STEPS *st, unsigned int from, unsigned int to )
{
    return from < to && mem_cmp( st->disk + from * 32, st->ondisk + from * 32, (to - from) * 32 ) != 0;
}

/* The pieces of a long name in [from, to), which the write about to be
   made would leave standing in front of an entry they are not part of,
   or in front of their own with the rest of the long name gone: deleted
   on the disk by a write of sector "sec" as the disk has it.  Where the
   image still holds what the disk does, it loses them too; a stash not
   written yet stays to be written.  A kept copy's are never touched.
   0, or -1. */
static int steps_strand( STEPS *st, unsigned int sec, unsigned int from, unsigned int to )
{
    unsigned int idx;

    for ( idx = from; idx < to; idx++ ) {
        if ( !steps_piece( st->ondisk, idx ) ) {
            continue;
        }
        if ( mem_cmp( st->disk + idx * 32, st->ondisk + idx * 32, 32 ) == 0 ) {
            if ( st->hold[idx] != 0 ) {
                return -1;
            }
            st->disk[idx * 32] = DEL_MARK;
        }
        st->ondisk[idx * 32] = DEL_MARK;
    }
    return st->write && dir_write_sec( st->dir, st->ondisk, sec ) != 0 ? -1 : 0;
}

/* Sector "sec" as it is to be now: every kept copy in it whole and before
   the end mark, or nothing is written - and then written, unless this is
   the working out.  First the pieces of long names that would be left
   wrong: this sector's own loose ones are deleted in its write; a long
   name on the disk that runs from the sector before into this one, when
   this write changes what it leads to, loses the pieces in the sector
   before, and one that runs from this sector into the next, when this
   write changes its start, loses those in the next - each by a write of
   that sector first (steps_strand).  So after any write no piece of a
   long name stands in front of an entry it is not part of, nor in front
   of its own with the rest of it gone.  0, or -1. */
static int steps_put( STEPS *st, unsigned int sec )
{
    unsigned int idx, grp, first = sec * st->per, last = (sec + 1) * st->per, from, to;
    const uint8_t *ent;

    if ( last > st->nent ) {
        last = st->nent;
    }
    for ( idx = first; idx < last; idx++ ) {
        if ( steps_loose( st, idx ) ) {
            st->disk[idx * 32] = DEL_MARK;
        }
    }
    ent = st->disk + first * 32;
    if ( first > 0 && first < last && steps_piece( st->ondisk, first - 1 ) && ent[0] != 0 &&
         ent[0] != DEL_MARK && !steps_kept_there( st, first - 1 ) ) {
        for ( to = first; to < last && steps_piece( st->ondisk, to ); to++ ) {
        }
        for ( from = first - 1; from > first - st->per && steps_piece( st->ondisk, from - 1 ); from-- ) {
        }
        if ( steps_changes( st, first, to < last ? to + 1 : last ) &&
             steps_strand( st, sec - 1, from, first ) != 0 ) {
            return -1;
        }
    }
    if ( last < st->nent && last > first && steps_piece( st->ondisk, last ) &&
         steps_piece( st->ondisk, last - 1 ) && !steps_kept_there( st, last ) ) {
        for ( from = last - 1; from > first && steps_piece( st->ondisk, from - 1 ); from-- ) {
        }
        for ( to = last + 1; to < last + st->per && to < st->nent && steps_piece( st->ondisk, to ); to++ ) {
        }
        if ( steps_changes( st, from, last ) && steps_strand( st, sec + 1, last, to ) != 0 ) {
            return -1;
        }
    }
    st->dirty[sec] = 0;
    for ( idx = first; idx < last; idx++ ) {
        if ( steps_holder( st, idx ) == 0 ) {
            continue;
        }
        grp = st->hold[idx] - 1;
        if ( idx >= st->end ||
             mem_cmp( st->disk + idx * 32, st->want + (st->start[grp] + idx - st->home[grp]) * 32, 32 ) != 0 ) {
            return -1;
        }
    }
    if ( st->write && dir_write_sec( st->dir, st->disk, sec ) != 0 ) {
        return -1;
    }
    mem_cpy( st->ondisk + sec * vol.bps, st->disk + sec * vol.bps, vol.bps );
    return 0;
}

/* Room for "count" entries in a row, from "from" on, that hold nothing
   needed and start no further on than the end mark: the shortest such
   run there is, so that the long runs are left for long names - one
   just as long is taken at once.  NO_ROOM. */
static unsigned int steps_room( STEPS *st, unsigned int count, unsigned int from )
{
    unsigned int idx = from, run, best = NO_ROOM, best_run = 0;

    while ( idx < st->nent && idx <= st->end ) {
        if ( st->hold[idx] != 0 ) {
            idx++;
            continue;
        }
        for ( run = 1; idx + run < st->nent && st->hold[idx + run] == 0; run++ ) {
        }
        if ( run == count ) {
            return idx;
        }
        if ( run > count && (best == NO_ROOM || run < best_run) ) {
            best = idx;
            best_run = run;
        }
        idx += run;
    }
    return best;
}

/* The stashes made since the last time, written, last sector first: a
   stash across two sectors has its 8.3 entry on the disk before its long
   name, never the long name in front of an entry that is not its own.
   The room they gave up can be used from now on.  0, or -1. */
static int steps_flush( STEPS *st )
{
    unsigned int sec, idx, part;

    for ( sec = st->hi; sec > st->lo; sec-- ) {
        if ( st->dirty[sec - 1] ) {
            st->dirty[sec - 1] = 0;
            if ( steps_put( st, sec - 1 ) != 0 ) {
                return -1;
            }
        }
    }
    st->lo = st->secs;
    st->hi = 0;
    for ( idx = 0; idx < st->nfreed; idx++ ) {
        for ( part = 0; part < st->freed_len[idx]; part++ ) {
            if ( st->hold[st->freed[idx] + part] == FRESH ) {
                st->hold[st->freed[idx] + part] = 0;
            }
        }
    }
    st->nfreed = 0;
    return 0;
}

/* sector "sec" is to be written with the next stashes */
static void steps_dirty( STEPS *st, unsigned int sec )
{
    st->dirty[sec] = 1;
    if ( sec < st->lo ) {
        st->lo = sec;
    }
    if ( sec + 1 > st->hi ) {
        st->hi = sec + 1;
    }
}

/* Group "grp" copied to "at", which is its kept copy from now on; the
   write waits for steps_flush().  Entries of a long name right in front
   of it that belong to no kept copy - what is left of one given up - are
   deleted, so that they are never read as its long name: in the stash's
   own sector with it, and in the sector before by a write of their own
   first.  0, or -1. */
static int steps_stash( STEPS *st, unsigned int grp, unsigned int at )
{
    unsigned int count = steps_count( st, grp ), sec, idx, left = at;
    uint8_t *ent;

    if ( st->nfreed == st->per && steps_flush( st ) != 0 ) {
        return -1;
    }
    while ( left > st->front ) {
        ent = st->disk + (left - 1) * 32;
        if ( st->hold[left - 1] != 0 || ent[0] == 0 || ent[0] == DEL_MARK || !IS_LFN( ent ) ) {
            break;
        }
        left--;
    }
    if ( left / st->per < at / st->per && steps_flush( st ) != 0 ) {
        return -1;
    }
    for ( idx = left; idx < at; idx++ ) {
        st->disk[idx * 32] = DEL_MARK;
        steps_dirty( st, idx / st->per );
    }
    if ( left / st->per < at / st->per && steps_flush( st ) != 0 ) {
        return -1;
    }
    mem_cpy( st->disk + at * 32, st->want + st->start[grp] * 32, count * 32 );
    steps_end( st, at, at + count );
    steps_keep( st, grp, at, 1 );
    for ( sec = at / st->per; sec <= (at + count - 1) / st->per; sec++ ) {
        steps_dirty( st, sec );
    }
    return 0;
}

/* No run of "count" free entries from "from" on, though the free entries
   may be there, apart: the window of "count" entries with the fewest in
   it to move - and only one-entry groups, which fit anywhere - has those
   stashed into free entries outside it, and written.  The window, or
   NO_ROOM; -1 in *rc when a write failed. */
static unsigned int steps_gather( STEPS *st, unsigned int count, unsigned int from, int *rc )
{
    unsigned int idx, part, need, grp, spot, best = NO_ROOM, best_need = count + 1;

    *rc = 0;
    for ( idx = from; idx + count <= st->nent && idx < st->end; idx++ ) {
        for ( need = part = 0; part < count; part++ ) {
            grp = st->hold[idx + part];
            if ( grp == FRESH || (grp != 0 && steps_count( st, grp - 1 ) != 1) ) {
                break;
            }
            need += grp != 0;
        }
        if ( part == count && need < best_need ) {
            best = idx;
            best_need = need;
        }
    }
    for ( part = 0; best != NO_ROOM && part < count; part++ ) {
        grp = steps_holder( st, best + part );
        if ( grp == 0 ) {
            continue;
        }
        for ( spot = from; spot <= st->end && spot < st->nent; spot++ ) {
            if ( st->hold[spot] == 0 && (spot < best || spot >= best + count) ) {
                break;
            }
        }
        if ( spot > st->end || spot >= st->nent ) {
            best = NO_ROOM;                 /* nowhere for it: as it was */
        } else if ( steps_stash( st, grp - 1, spot ) != 0 ) {
            *rc = -1;
            return NO_ROOM;
        }
    }
    *rc = steps_flush( st );
    return *rc == 0 ? best : NO_ROOM;
}

/* the group of the new order whose place takes in entry "idx", looked
   for from the first one not yet whole; ngroups when none does */
static unsigned int steps_group( const STEPS *st, unsigned int idx )
{
    unsigned int grp = st->done;

    while ( grp < st->ngroups && st->start[grp + 1] <= idx ) {
        grp++;
    }
    return grp;
}

/* where a step that has to stop at "cut" stops: at the start of the
   group of the new order "cut" falls inside, so that no part of a long
   name is left in front of what the sector still holds */
static unsigned int steps_edge( const STEPS *st, unsigned int cut )
{
    unsigned int grp = steps_group( st, cut );

    return grp < st->ngroups && st->start[grp] < cut ? st->start[grp] : cut;
}

/* the end of the group of the new order that lies across "stop", the end
   of a sector; "stop" when none does */
static unsigned int steps_across( const STEPS *st, unsigned int stop )
{
    unsigned int grp = steps_group( st, stop );

    return grp < st->ngroups && st->start[grp] < stop ? st->start[grp + 1] : stop;
}

/* room for "count" from "from" on; failing that, the room the stashes
   not yet written gave up is set free by writing them, and looked at
   too, and last a run is gathered.  NO_ROOM; -1 in *rc when a write
   failed. */
static unsigned int steps_find( STEPS *st, unsigned int count, unsigned int from, int *rc )
{
    unsigned int room = steps_room( st, count, from );

    *rc = 0;
    if ( room == NO_ROOM && st->nfreed ) {
        *rc = steps_flush( st );
        room = *rc == 0 ? steps_room( st, count, from ) : NO_ROOM;
    }
    if ( room == NO_ROOM && *rc == 0 ) {
        room = steps_gather( st, count, from, rc );
    }
    return room;
}

/* Entries "from" to "to", at the start of the next sector, where the
   rest of a long name of the new order goes that a step is about to
   begin: made to hold nothing that the part written first could be read
   as the long name of - kept copies stashed past "to", what else is
   there deleted - and that written with the step's stashes.  0; 1 when
   there is no room for a kept copy; -1 when a write failed. */
static int steps_clear( STEPS *st, unsigned int from, unsigned int to )
{
    unsigned int idx, grp, room;
    int rc;

    for ( idx = from; idx < to; idx++ ) {
        grp = steps_holder( st, idx );
        if ( grp == 0 ) {
            continue;
        }
        room = steps_find( st, steps_count( st, grp - 1 ), to, &rc );
        if ( rc != 0 ) {
            return -1;
        }
        if ( room == NO_ROOM ) {
            return 1;
        }
        if ( steps_stash( st, grp - 1, room ) != 0 ) {
            return -1;
        }
    }
    if ( steps_flush( st ) != 0 ) {
        return -1;
    }
    for ( idx = from; idx < to && idx < st->end; idx++ ) {
        if ( st->hold[idx] == 0 && st->disk[idx * 32] != DEL_MARK ) {
            st->disk[idx * 32] = DEL_MARK;
            steps_dirty( st, idx / st->per );
        }
    }
    return 0;
}

/* 1 = written in its new order; 0 = there is no order (only when working
   it out); -1 = a write failed, or the steps went wrong part way */
static int steps_run( STEPS *st )
{
    unsigned int sec, idx, at = 0, stop, cut, grp, room, old_end, tail, limit;
    int fail = st->write ? -1 : 0, dirty, rc;

    /* What lies past the end mark is cleared first: a stash that moves
       the end mark on must bring nothing else into sight. */
    for ( sec = st->end / st->per; sec < st->secs; sec++ ) {
        dirty = 0;
        for ( idx = sec * st->per > st->end ? sec * st->per : st->end;
              idx < (sec + 1) * st->per && idx < st->nent; idx++ ) {
            if ( st->disk[idx * 32] != 0 ) {
                mem_set( st->disk + idx * 32, 0, 32 );
                dirty = 1;
            }
        }
        if ( dirty && steps_put( st, sec ) != 0 ) {
            return fail;
        }
    }

    for ( sec = 0; sec < st->secs; sec++ ) {
        stop = (sec + 1) * st->per;
        while ( at < stop ) {
            /* a long name of the new order across the end of the sector:
               where the rest of it goes is cleared first, and the step's
               stashes keep out of it; with no room for that, the step
               stops where the long name starts */
            cut = stop;
            tail = steps_across( st, stop );
            if ( tail > stop ) {
                rc = steps_clear( st, stop, tail );
                if ( rc < 0 ) {
                    return fail;
                }
                if ( rc > 0 ) {
                    if ( steps_edge( st, stop ) > at ) {
                        cut = steps_edge( st, stop );
                    }
                    tail = stop;
                }
            }
            limit = cut;
            /* the kept copies the step would write over and leave not
               whole anywhere: stashed past the step, or the step ends
               before the first that cannot be */
            idx = at;
            while ( idx < cut ) {
                if ( steps_holder( st, idx ) == 0 ) {
                    idx++;
                    continue;
                }
                grp = st->hold[idx] - 1;
                if ( st->home[grp] == st->start[grp] || st->start[grp + 1] <= cut ) {
                    idx = st->home[grp] + steps_count( st, grp );   /* safe as it is */
                    continue;
                }
                room = steps_find( st, steps_count( st, grp ), cut == stop ? tail : cut, &rc );
                if ( rc != 0 ) {
                    return fail;
                }
                if ( room == NO_ROOM ) {
                    /* a shorter step, all looked at again: one that ends
                       where an entry of the new order starts */
                    cut = st->home[grp] > at ? st->home[grp] : at;
                    idx = at;
                    if ( steps_edge( st, cut ) > at ) {
                        cut = steps_edge( st, cut );
                    } else if ( steps_edge( st, cut ) < cut ) {
                        /* it would end inside the long name it starts
                           with: the one in the way goes past that long
                           name instead, when there is room, and the whole
                           step is looked at again; when there is none, the
                           step writes part of the long name */
                        room = steps_find( st, steps_count( st, grp ),
                                           st->start[steps_group( st, cut ) + 1], &rc );
                        if ( rc != 0 || (room != NO_ROOM && steps_stash( st, grp, room ) != 0) ) {
                            return fail;
                        }
                        if ( room != NO_ROOM ) {
                            cut = limit;
                        }
                    }
                    continue;
                }
                if ( steps_stash( st, grp, room ) != 0 ) {
                    return fail;
                }
            }
            if ( cut == at ) {
                /* the very next entry is in the way: anywhere past it */
                if ( steps_holder( st, at ) == 0 ) {
                    return fail;
                }
                grp = st->hold[at] - 1;
                room = steps_find( st, steps_count( st, grp ), at, &rc );
                if ( rc != 0 || room == NO_ROOM || steps_stash( st, grp, room ) != 0 ) {
                    return fail;
                }
                continue;
            }

            /* the stashes, and then the step */
            if ( steps_flush( st ) != 0 ) {
                return fail;
            }
            dirty = mem_cmp( st->disk + at * 32, st->want + at * 32, (cut - at) * 32 ) != 0;
            old_end = st->end;
            if ( dirty ) {
                mem_cpy( st->disk + at * 32, st->want + at * 32, (cut - at) * 32 );
                steps_end( st, at, cut );
            }
            at = cut;
            st->front = at;
            while ( st->done < st->ngroups && st->start[st->done + 1] <= at ) {
                steps_keep( st, st->done, st->start[st->done], 0 );
                st->done++;
            }
            for ( idx = st->end; idx < old_end; idx++ ) {
                if ( steps_holder( st, idx ) != 0 ) {
                    return fail;            /* a kept copy put out of sight */
                }
            }
            if ( dirty && steps_put( st, sec ) != 0 ) {
                return fail;
            }
        }
    }
    if ( st->done != st->ngroups || mem_cmp( st->disk, st->want, st->secs * vol.bps ) != 0 ) {
        return fail;
    }
    return 1;
}

/* The steps worked out ("write" 0) or made (1), from what dir_arrange
   left: 1, 0 or -1 as steps_run() */
static int steps_make( DIRBUF *dir, int write )
{
    STEPS st;
    unsigned int idx, grp, part, begin, count;
    int rc;

    mem_set( &st, 0, sizeof( st ) );
    st.dir = dir;
    st.want = dir->data;
    st.write = write;
    st.per = vol.bps / 32;
    st.secs = dir->fixed_root ? vol.root_secs : dir->clus.count * vol.spc;
    st.nent = dir->nent;
    st.disk = (uint8_t *)xalloc( st.secs * vol.bps );
    mem_cpy( st.disk, arranged.old, st.secs * vol.bps );
    st.ondisk = (uint8_t *)xalloc( st.secs * vol.bps );
    mem_cpy( st.ondisk, arranged.old, st.secs * vol.bps );
    st.hold = (unsigned int *)xzalloc( st.secs * st.per * sizeof( unsigned int ) );
    st.start = (unsigned int *)xalloc( (arranged.new_end + 1) * sizeof( unsigned int ) );
    st.home = (unsigned int *)xalloc( (arranged.new_end + 1) * sizeof( unsigned int ) );
    st.dirty = (uint8_t *)xzalloc( st.secs );
    st.lo = st.secs;
    st.freed = (unsigned int *)xalloc( st.per * sizeof( unsigned int ) );
    st.freed_len = (unsigned int *)xalloc( st.per * sizeof( unsigned int ) );
    while ( st.end < st.nent && st.disk[st.end * 32] != 0 ) {
        st.end++;
    }

    /* the groups of the new order, and each one's kept copy: where it
       was, which is still whole on the disk */
    for ( idx = begin = 0; idx < arranged.new_end; idx++ ) {
        if ( !IS_LFN( st.want + idx * 32 ) ) {
            st.start[st.ngroups++] = begin;
            begin = idx + 1;
        }
    }
    st.start[st.ngroups] = begin;
    rc = begin == arranged.new_end;
    for ( grp = 0; grp < st.ngroups && rc; grp++ ) {
        count = steps_count( &st, grp );
        st.home[grp] = arranged.from[st.start[grp]];
        for ( part = 0; part < count && rc; part++ ) {
            idx = st.home[grp] + part;
            rc = arranged.from[st.start[grp] + part] == idx && idx < st.end && st.hold[idx] == 0 &&
                 mem_cmp( st.disk + idx * 32, st.want + (st.start[grp] + part) * 32, 32 ) == 0;
            st.hold[idx] = grp + 1;
        }
    }
    rc = rc ? steps_run( &st ) : write ? -1 : 0;
    xfree( st.disk );
    xfree( st.ondisk );
    xfree( st.hold );
    xfree( st.start );
    xfree( st.home );
    xfree( st.dirty );
    xfree( st.freed );
    xfree( st.freed_len );
    return rc;
}

static int rewrite_steps( DIRBUF *dir )
{
    int rc = steps_make( dir, 0 );

    return rc == 1 ? steps_make( dir, 1 ) : rc;
}

/* a directory written where it is */
int dir_rewrite( unsigned int dirno )
{
    DIRBUF *dir = &dirs[dirno].buf;
    uint32_t first = dir->fixed_root ? 0 : dir->clus.count ? dir->clus.items[0] : 0, bad;
    int rc = 0;

    fe_activity( ACT_SORT, first, dir->fixed_root ? 0 : dir->clus.count );
    if ( arranged.old != NULL && arranged.dirno == dirno && arranged.sorted ) {
        rc = rewrite_twice( dir, arranged.old, arranged.old_end, arranged.new_end );
        if ( rc == 0 ) {
            /* the steps go over every sector of it as it was */
            bad = dir_old_whole();
            if ( bad != 0 ) {
                fe_activity( ACT_IDLE, 0, 0 );
                move_error_clus = bad;
                return DFE_READ;
            }
            rc = rewrite_steps( dir );
        }
        if ( rc == 0 ) {
            /* no order of writes keeps every entry: squeezed, not sorted */
            unsorted_dirs++;
            rc = dir_unsort( dirno ) ? 0 : 1;
        }
    }
    /* squeezed only: first sector to last (DIRS.C) */
    rc = rc == 0 ? dir_write_all( dir ) : rc < 0 ? -1 : 0;
    fe_activity( ACT_IDLE, 0, 0 );
    if ( rc != 0 ) {
        move_error_clus = first;
        return DFE_WRITE;
    }
    dir_live( dirno );
    return 0;
}
