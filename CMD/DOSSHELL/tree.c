/*
 * TREE.C - a drive's directories.
 *
 * A DRIVE IS READ ONCE, all of its directories, the first time it is
 * shown - the way the MS-DOS Shell reads one, and for the same reason:
 * the tree can then say which directories have more inside them before
 * anybody opens one.  Only directories are kept; a directory's files
 * are read when it is the one being shown (FILES.C).  The tree stays
 * until Refresh, or until something the shell itself does changes it -
 * a directory made or deleted goes in or comes out without the disk
 * being read again.
 *
 * THE NODES ARE AN ARRAY IN THE ORDER THE SCREEN LISTS THEM: a
 * directory, then everything inside it, then its next sibling.  So the
 * lines that show are a walk down the array that skips what is under a
 * closed node (vis_build), and a node's children are the nodes after it
 * that name it as their parent.
 *
 * ONE DIRECTORY'S NAMES ARE ALL TAKEN BEFORE ANY OF THEM IS ENTERED.
 * The classic search calls keep their place in one transfer area, so
 * two searches cannot be in progress at once - and the names want
 * sorting anyway.
 */
#include "shell.h"

static DTREE        trees[26];
static FINDREC      rec;
static char         scan_path[PATH_MAX + 16];
static unsigned int scan_count;
static int          scan_failed;

int tree_reading;                       /* a drive is being read now */

/* ------------------------------------------------------------------ */
/* the array                                                           */
/* ------------------------------------------------------------------ */

static void tree_free( DTREE *tree )
{
    int index;

    for ( index = 0; index < tree->count; index++ ) {
        xfree( tree->node[index].name );
    }
    xfree( tree->node );
    xfree( tree->vis );
    tree->node = NULL;
    tree->vis = NULL;
    tree->count = tree->cap = tree->nvis = tree->vis_cap = 0;
    tree->valid = 0;
}

/* A DRIVE THAT DOES NOT FIT IN MEMORY IS A DRIVE THAT CANNOT BE READ,
   not the end of the shell: the tree's memory is asked for with
   try_alloc, and a refusal fails the drive the way a missing disk does,
   with the settings and the program list still to be saved at the end.
   A copy of a name, or NULL when there is no room for one. */
static char *name_copy( const char *name )
{
    unsigned int len = str_len( name ) + 1;
    char *copy = (char *)try_alloc( len );

    if ( copy ) {
        mem_cpy( copy, name, len );
    }
    return copy;
}

/* Room for one more node at "at", the ones from there on moved up: its
   index, or -1 with the tree as it was when there is no memory.  "name"
   is a name_copy() that the tree keeps - the caller frees it only when
   the answer is -1.  The list of lines showing needs no copy when it
   grows: vis_build makes it again after every change. */
static int node_insert( DTREE *tree, int at, char *name, int parent, int depth )
{
    TNODE *bigger;
    int *vis, index;
    unsigned int cap;

    if ( tree->count == tree->cap ) {
        cap = (unsigned int)tree->cap;
        bigger = (TNODE *)vec_grow( tree->node, (unsigned int)tree->count, &cap, sizeof( TNODE ), 64 );
        if ( bigger == NULL ) {
            return -1;
        }
        tree->node = bigger;
        tree->cap = (int)cap;
    }
    if ( tree->count == tree->vis_cap ) {
        cap = (unsigned int)tree->vis_cap;
        vis = (int *)vec_grow( tree->vis, 0, &cap, sizeof( int ), 64 );
        if ( vis == NULL ) {
            return -1;
        }
        tree->vis = vis;
        tree->vis_cap = (int)cap;
    }
    if ( at < tree->count ) {
        mem_cpy( tree->node + at + 1, tree->node + at, (unsigned int)(tree->count - at) * sizeof( TNODE ) );
        for ( index = at + 1; index <= tree->count; index++ ) {
            if ( tree->node[index].parent >= at ) {
                tree->node[index].parent++;
            }
        }
    }
    tree->count++;
    tree->node[at].name = name;
    tree->node[at].parent = parent;
    tree->node[at].depth = (uint8_t)depth;
    tree->node[at].flags = 0;
    return at;
}

/* the index just past a node and everything inside it */
static int subtree_end( DTREE *tree, int node )
{
    int index = node + 1;

    while ( index < tree->count && tree->node[index].depth > tree->node[node].depth ) {
        index++;
    }
    return index;
}

/* which of a node's children is the last: the tree's lines need it */
static void fix_last( DTREE *tree, int parent )
{
    int index, last = -1, end = subtree_end( tree, parent );

    for ( index = parent + 1; index < end; index++ ) {
        if ( tree->node[index].parent == parent ) {
            tree->node[index].flags &= ~TN_LAST;
            last = index;
        }
    }
    if ( last >= 0 ) {
        tree->node[last].flags |= TN_LAST;
        tree->node[parent].flags |= TN_KIDS;
    } else {
        tree->node[parent].flags &= ~(TN_KIDS | TN_OPEN);
    }
}

static void vis_build( DTREE *tree )
{
    int index, depth, closed = 0x7FFF;

    tree->nvis = 0;
    for ( index = 0; index < tree->count; index++ ) {
        depth = tree->node[index].depth;
        if ( depth > closed ) {
            continue;                   /* under a node that is shut */
        }
        tree->vis[tree->nvis++] = index;
        closed = (tree->node[index].flags & TN_OPEN) ? 0x7FFF : depth;
    }
}

/* ------------------------------------------------------------------ */
/* reading a drive                                                     */
/* ------------------------------------------------------------------ */

static void sort_names( char **names, int count )
{
    int gap, step, index, at;
    char *held;

    for ( step = sort_gap_top( count ); step >= 0; step-- ) {
        gap = sort_gaps[step];
        for ( index = gap; index < count; index++ ) {
            held = names[index];
            for ( at = index; at >= gap && str_icmp( names[at - gap], held ) > 0; at -= gap ) {
                names[at] = names[at - gap];
            }
            names[at] = held;
        }
    }
}

/* THE COUNT ON THE SCREEN FOLLOWS THE CLOCK (busy_due, UI.C), not the
   count: five times a second, however many directories that was.  It
   was every thirty-two of them, and a drive that takes its time over
   one directory - a CD-ROM with thousands of files in it - left a
   number standing still that looked like a machine that had stopped. */
static void scan_note( void )
{
    char line[48], num[16];

    if ( !busy_due() ) {
        return;
    }
    str_cpy( line, "Directories read: " );
    str_catn( line, fmt_num( scan_count, 0, num ), sizeof( line ) );
    busy_show( "Reading disk information...", line );
}

/* one more name in scan_dir's list: 0 when there is no memory for it */
static int name_add( char ***names, int *count, unsigned int *cap, const char *name )
{
    char **bigger;

    if ( (unsigned int)*count == *cap ) {
        bigger = (char **)vec_grow( *names, (unsigned int)*count, cap, sizeof( char * ), 32 );
        if ( bigger == NULL ) {
            return 0;
        }
        *names = bigger;
    }
    (*names)[*count] = name_copy( name );
    if ( (*names)[*count] == NULL ) {
        return 0;
    }
    (*count)++;
    return 1;
}

/* The directories inside "node", whose path with a backslash after it
   is in scan_path, and theirs.  Each name's copy is handed to the tree,
   not copied a second time; what is left in names[] at the end is what
   a failure kept out of it. */
static void scan_dir( DTREE *tree, int node )
{
    char **names = NULL;
    int count = 0, index, child, rc;
    unsigned int cap = 0;
    uint32_t handle;
    unsigned int len = str_len( scan_path );
    uint16_t attrs = (uint16_t)(0x1010 | (opt.show_hidden ? ATTR_HIDDEN | ATTR_SYSTEM : 0));

    if ( len > PATH_MAX - 16 ) {
        return;                         /* deeper than a path can say */
    }
    str_cpy( scan_path + len, "*.*" );
    rc = sys_find_first( scan_path, attrs, &rec, &handle );
    if ( rc == 0 ) {
        do {
            if ( !(rec.attr & ATTR_DIR) || rec.name[0] == '.' ) {
                continue;
            }
            if ( !name_add( &names, &count, &cap, rec.name ) ) {
                scan_failed = -1;       /* err_text's "not enough memory" */
                break;
            }
        } while ( sys_find_next( handle, &rec ) == 0 );
        sys_find_close( handle );
    } else if ( node == 0 && rc != ERR_NOMORE && rc != ERR_NOFILE ) {
        scan_failed = rc;
    }
    if ( sys_crit_seen() ) {
        scan_failed = ERR_NOTREADY;
    }
    scan_path[len] = 0;
    sort_names( names, count );
    for ( index = 0; index < count && !scan_failed; index++ ) {
        child = node_insert( tree, tree->count, names[index], node,
                             tree->node[node].depth + 1 );
        if ( child < 0 ) {
            scan_failed = -1;
            break;
        }
        names[index] = NULL;            /* the tree's now */
        scan_count++;
        scan_note();
        /* Only a directory whose whole path tree_path can write is gone
           into: one that fitted scan_path but not PATH_MAX was given a
           path with a name missing from the middle of it. */
        if ( len + str_len( tree->node[child].name ) + 2 < PATH_MAX ) {
            str_cpy( scan_path + len, tree->node[child].name );
            str_catn( scan_path, "\\", sizeof( scan_path ) );
            scan_dir( tree, child );
            scan_path[len] = 0;
        }
        if ( index == count - 1 ) {
            tree->node[child].flags |= TN_LAST;
        }
    }
    if ( count ) {
        tree->node[node].flags |= TN_KIDS;
    }
    for ( index = 0; index < count; index++ ) {
        xfree( names[index] );
    }
    xfree( names );
}

void tree_space( DTREE *tree )
{
    sys_volume_label( tree->drive, tree->label );
    sys_disk_space( tree->drive, &tree->free_kb, &tree->total_kb );
    sys_crit_seen();
}

void drive_root( char *buf, int drive )
{
    buf[0] = (char)('A' + drive);
    buf[1] = ':';
    buf[2] = '\\';
    buf[3] = 0;
}

/* A drive's tree: read now if it has not been, or if "reread".  NULL
   when the drive cannot be read - no disk in it, usually. */
DTREE *tree_get( int drive, int reread )
{
    DTREE *tree;
    char *root;

    if ( drive < 0 || drive >= 26 ) {
        return NULL;
    }
    tree = &trees[drive];
    if ( tree->valid && !reread ) {
        return tree;
    }
    tree_free( tree );
    tree->drive = drive;
    drive_root( scan_path, drive );
    scan_count = 0;
    scan_failed = 0;
    sys_crit_seen();
    root = name_copy( "" );
    if ( root == NULL || node_insert( tree, 0, root, -1, 0 ) < 0 ) {
        xfree( root );
        scan_failed = -1;
    } else {
        tree_reading = 1;
        busy_show( "Reading disk information...", NULL );
        scan_dir( tree, 0 );
        tree_reading = 0;
    }
    tree->failed = scan_failed;
    if ( scan_failed ) {
        tree_free( tree );
        return NULL;
    }
    tree->node[0].flags |= TN_OPEN;
    vis_build( tree );
    tree_space( tree );
    tree->valid = 1;
    return tree;
}

/* why tree_get last gave NULL for the drive: -1 for memory, a DOS
   error, or 0 */
int tree_failed( int drive )
{
    return drive >= 0 && drive < 26 ? trees[drive].failed : 0;
}

/* ------------------------------------------------------------------ */
/* asking it things                                                    */
/* ------------------------------------------------------------------ */

/* Every node is at most PATH_MAX / 2 deep: a name and its backslash are
   two characters at the least, and scan_dir only goes into a directory
   whose path fits in PATH_MAX.  The chain held 80, and a tree deeper
   than that lost the names nearest the root. */
void tree_path( DTREE *tree, int node, char *buf )
{
    int chain[PATH_MAX / 2], count = 0, index;

    drive_root( buf, tree->drive );
    for ( index = node; index > 0 && count < PATH_MAX / 2; index = tree->node[index].parent ) {
        chain[count++] = index;
    }
    while ( count ) {
        str_catn( buf, tree->node[chain[--count]].name, PATH_MAX );
        if ( count ) {
            str_catn( buf, "\\", PATH_MAX );
        }
    }
}

static int child_named( DTREE *tree, int parent, const char *name, unsigned int len )
{
    int index, end = subtree_end( tree, parent );

    for ( index = parent + 1; index < end; index++ ) {
        if ( tree->node[index].parent == parent && str_len( tree->node[index].name ) == len
             && str_nicmp( tree->node[index].name, name, len ) == 0 ) {
            return index;
        }
    }
    return -1;
}

/* the node a path names, or the last directory along it that exists */
int tree_find( DTREE *tree, const char *path )
{
    int node = 0, child;
    unsigned int len;

    if ( path[0] && path[1] == ':' ) {
        path += 2;
    }
    for ( ;; ) {
        while ( *path == '\\' ) {
            path++;
        }
        if ( *path == 0 ) {
            return node;
        }
        for ( len = 0; path[len] && path[len] != '\\'; len++ ) {
        }
        child = child_named( tree, node, path, len );
        if ( child < 0 ) {
            return node;
        }
        node = child;
        path += len;
    }
}

/* the line a node is on, with whatever hid it opened */
int tree_vis_of( DTREE *tree, int node )
{
    int index, changed = 0;

    for ( index = tree->node[node].parent; index >= 0; index = tree->node[index].parent ) {
        if ( !(tree->node[index].flags & TN_OPEN) ) {
            tree->node[index].flags |= TN_OPEN;
            changed = 1;
        }
    }
    if ( changed ) {
        vis_build( tree );
    }
    for ( index = 0; index < tree->nvis; index++ ) {
        if ( tree->vis[index] == node ) {
            return index;
        }
    }
    return 0;
}

void tree_open( DTREE *tree, int node, int whole_branch )
{
    int index, end = subtree_end( tree, node );

    if ( tree->node[node].flags & TN_KIDS ) {
        tree->node[node].flags |= TN_OPEN;
    }
    if ( whole_branch ) {
        for ( index = node + 1; index < end; index++ ) {
            if ( tree->node[index].flags & TN_KIDS ) {
                tree->node[index].flags |= TN_OPEN;
            }
        }
    }
    vis_build( tree );
}

void tree_open_all( DTREE *tree )
{
    tree_open( tree, 0, 1 );
}

void tree_close( DTREE *tree, int node )
{
    tree->node[node].flags &= ~TN_OPEN;
    vis_build( tree );
}

/* ------------------------------------------------------------------ */
/* what the shell itself changed                                       */
/* ------------------------------------------------------------------ */

/* a directory made inside "parent": into the tree where its name sorts.
   Its node, or -1 when there is no memory for it. */
int tree_add( DTREE *tree, int parent, const char *name )
{
    int index, end = subtree_end( tree, parent ), at = end;
    char *copy = name_copy( name );

    if ( copy == NULL ) {
        return -1;
    }
    for ( index = parent + 1; index < end; index++ ) {
        if ( tree->node[index].parent == parent && str_icmp( tree->node[index].name, name ) > 0 ) {
            at = index;
            break;
        }
    }
    at = node_insert( tree, at, copy, parent, tree->node[parent].depth + 1 );
    if ( at < 0 ) {
        xfree( copy );
        return -1;
    }
    fix_last( tree, parent );
    tree->node[parent].flags |= TN_OPEN;
    vis_build( tree );
    return at;
}

/* a directory deleted: out, with whatever the tree had inside it */
void tree_remove( DTREE *tree, int node )
{
    int end = subtree_end( tree, node ), gone = end - node, index;
    int parent = tree->node[node].parent;

    if ( node <= 0 ) {
        return;
    }
    for ( index = node; index < end; index++ ) {
        xfree( tree->node[index].name );
    }
    mem_cpy( tree->node + node, tree->node + end, (unsigned int)(tree->count - end) * sizeof( TNODE ) );
    tree->count -= gone;
    for ( index = node; index < tree->count; index++ ) {
        if ( tree->node[index].parent >= end ) {
            tree->node[index].parent -= gone;
        }
    }
    fix_last( tree, parent );
    vis_build( tree );
}
