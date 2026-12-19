/*
 * FATWALK.C - directories walked by name, and which files are in more
 * than one piece (FATWALK.H).  CHKDSK's FRAG.C and SCANDISK's each had
 * a copy of this; what each one says about the answer stays its own.
 *
 * Path components and the file pattern may use either 8.3 or long
 * names; wildcards follow FCB rules against the 8.3 name and Windows
 * 95 rules against the long name.  Like the DOS FCB search CHKDSK's
 * report replaces, only ordinary files are looked at (not hidden,
 * system, directory or label entries).  Nothing is written.
 */
#include "fatwalk.h"

void iter_init( DITER *it, DIRBUF *dir )
{
    it->dir = dir;
    it->idx = 0;
    it->lname[0] = 0;
    lfn_begin( &it->run );
}

uint8_t *dir_next( DITER *it )
{
    uint8_t *ent;

    while ( it->idx < it->dir->nent ) {
        ent = it->dir->data + it->idx * DE_LEN;
        it->idx++;
        if ( ent[0] == 0 ) {
            break;
        }
        if ( ent[0] == DEL_MARK ) {
            lfn_begin( &it->run );
            continue;
        }
        if ( IS_LFN( ent ) ) {
            if ( !lfn_add( &it->run, ent, it->idx - 1 ) ) {
                lfn_begin( &it->run );
                lfn_add( &it->run, ent, it->idx - 1 );
            }
            continue;
        }
        if ( it->run.active && lfn_match( &it->run, ent ) ) {
            lfn_oem( &it->run, it->lname );
        } else {
            it->lname[0] = 0;
        }
        lfn_begin( &it->run );
        sfn_name( ent, it->sname );
        return ent;
    }
    return NULL;
}

/*
 * Step from directory *cur into component name.  *path grows by the
 * name as stored on disk.  Returns 0 on success.
 */
static int step( uint32_t *cur, char **path, const char *name, DITER *it )
{
    DIRBUF dir;
    uint8_t *ent;
    char *np;
    uint32_t clus;
    int found = 0;

    if ( str_icmp( name, "." ) == 0 ) {
        return 0;
    }
    if ( dir_load_first( &dir, *cur ) != 0 ) {
        dir_free( &dir );
        return -1;
    }
    iter_init( it, &dir );
    while ( (ent = dir_next( it )) != NULL ) {
        if ( !(ent[DE_ATTR] & A_DIR) || (ent[DE_ATTR] & A_VOLID) == A_VOLID ) {
            continue;
        }
        if ( str_icmp( name, ".." ) == 0 ) {
            if ( sfn_is_dot( ent ) != 2 ) {
                continue;
            }
        } else if ( str_icmp( name, it->sname ) != 0 &&
                    (!it->lname[0] || str_icmp( name, it->lname ) != 0) ) {
            continue;
        }
        clus = entry_first( ent );
        if ( vol.fattype == 32 && clus == vol.root_clus ) {
            clus = 0;
        }
        if ( str_icmp( name, ".." ) == 0 ) {
            /* drop the last component of the displayed path */
            np = *path + str_len( *path );
            while ( np > *path + 3 && np[-1] != '\\' ) {
                np--;
            }
            if ( np > *path + 3 ) {
                np--;
            }
            *np = 0;
        } else {
            np = path_dup( *path, it->lname[0] ? it->lname : it->sname );
            xfree( *path );
            *path = np;
        }
        *cur = clus;
        found = 1;
        break;
    }
    dir_free( &dir );
    return found ? 0 : -1;
}

int path_walk( uint32_t *cur, char **path, const char *src, DITER *it )
{
    char comp[LFN_MAX + 1];
    int len;

    while ( *src ) {
        while ( *src == '\\' ) {
            src++;
        }
        len = 0;
        while ( *src && *src != '\\' && len < LFN_MAX ) {
            comp[len++] = *src++;
        }
        comp[len] = 0;
        if ( len && step( cur, path, comp, it ) != 0 ) {
            return -1;
        }
    }
    return 0;
}

unsigned int chain_pieces( uint32_t clus )
{
    unsigned int count = 1, steps = 0;
    uint32_t     next;

    if ( !CLUS_OK( clus ) ) {
        return 0;
    }
    for ( ;; ) {
        next = fat_get( clus );
        if ( IS_EOC( next ) || !CLUS_OK( next ) || steps++ > vol.nclus ) {
            break;
        }
        if ( next != clus + 1 ) {
            count++;
        }
        clus = next;
    }
    return count;
}

int frag_files( const char *spec, void (*tell)( const char *name, unsigned int pieces ) )
{
    DITER *it = (DITER *)xalloc( sizeof( DITER ) );
    const char *slash = NULL, *pat;
    char *dirpart, *path, *full;
    char cwd[LFN_MAX + 1];
    uint32_t     cur = 0;
    unsigned int len, count;
    int found = 0, fragmented = 0, rc;
    DIRBUF dir;
    uint8_t *ent;

    for ( pat = spec; *pat; pat++ ) {
        if ( *pat == '\\' ) {
            slash = pat;
        }
    }
    len = slash ? (unsigned int)(slash - spec) + 1 : 0;
    dirpart = (char *)xalloc( len + 1 );
    mem_cpy( dirpart, spec, len );
    dirpart[len] = 0;
    pat = slash ? slash + 1 : spec;

    path = (char *)xalloc( 4 );
    path[0] = (char)('A' + vol.drive);
    path[1] = ':';
    path[2] = '\\';
    path[3] = 0;

    if ( dirpart[0] != '\\' && sys_get_cwd( vol.drive, cwd, sizeof( cwd ) ) == 0 &&
         path_walk( &cur, &path, cwd, it ) != 0 ) {
        cur = 0;                            /* current directory is gone */
        path[3] = 0;
    }
    if ( path_walk( &cur, &path, dirpart, it ) != 0 ) {
        rc = FRAG_BADPATH;
    } else {
        if ( dir_load_first( &dir, cur ) == 0 ) {
            iter_init( it, &dir );
            while ( (ent = dir_next( it )) != NULL ) {
                if ( ent[DE_ATTR] & (A_HIDDEN | A_SYSTEM | A_VOLID | A_DIR) ) {
                    continue;
                }
                if ( !fcb_match( pat, ent ) && !wild_match( pat, it->sname ) &&
                     !(it->lname[0] && wild_match( pat, it->lname )) ) {
                    continue;
                }
                found = 1;
                count = chain_pieces( entry_first( ent ) );
                if ( count > 1 ) {
                    fragmented = 1;
                    full = path_dup( path, it->lname[0] ? it->lname : it->sname );
                    tell( full, count );
                    xfree( full );
                }
            }
        }
        dir_free( &dir );
        rc = !found ? FRAG_NONE : fragmented ? FRAG_SOME : FRAG_WHOLE;
    }
    xfree( path );
    xfree( dirpart );
    xfree( it );
    return rc;
}
