/*
 * STRLIST.C - a list of names that grows, for the file boxes: EDIT's
 * and QBASIC's Open and Save As, and FBOX.C's (PMWRITE and MPLAY).
 *
 * THE SORT IS SHELL'S.  A directory of a few thousand names is too
 * many for a plain insertion sort.  Shell's sort is not stable, but
 * the names of one directory differ from each other ignoring case, so
 * no two of them compare equal and the order is the one an insertion
 * sort gives.
 */
#include "rt.h"
#include "strlist.h"

void sl_free( STRLIST *list )
{
    int index;

    for ( index = 0; index < list->count; index++ ) {
        xfree( list->item[index] );
    }
    xfree( list->item );
    list->item = NULL;
    list->count = list->cap = 0;
}

/* 0 when there is no memory for the name, or the list is as long as
   it may be: the name is left out, and the rest still shows */
int sl_add( STRLIST *list, const char *text )
{
    char **grown, *copy;
    int cap;

    if ( list->limit && list->count >= list->limit ) {
        return 0;
    }
    if ( list->count == list->cap ) {
        cap = list->cap ? list->cap * 2 : 64;
        grown = (char **)try_realloc( list->item, (unsigned int)cap * sizeof( char * ) );
        if ( grown == NULL ) {
            return 0;
        }
        list->item = grown;
        list->cap = cap;
    }
    copy = (char *)try_alloc( str_len( text ) + 1 );
    if ( copy == NULL ) {
        return 0;
    }
    str_cpy( copy, text );
    list->item[list->count++] = copy;
    return 1;
}

void sl_sort( STRLIST *list, int (*before)( const char *lhs, const char *rhs ) )
{
    int gap, index, back;
    char *hold;

    for ( gap = list->count / 2; gap > 0; gap /= 2 ) {
        for ( index = gap; index < list->count; index++ ) {
            hold = list->item[index];
            for ( back = index; back >= gap && before( hold, list->item[back - gap] ); back -= gap ) {
                list->item[back] = list->item[back - gap];
            }
            list->item[back] = hold;
        }
    }
}

/* by name, ignoring case; names that begin with a dot ("..") first,
   drives ("[-A-]") last */
int sl_edit_order( const char *lhs, const char *rhs )
{
    int lrank = lhs[0] == '.' ? 0 : lhs[0] == '[' ? 2 : 1;
    int rrank = rhs[0] == '.' ? 0 : rhs[0] == '[' ? 2 : 1;

    if ( lrank != rrank ) {
        return lrank < rrank;
    }
    return str_icmp( lhs, rhs ) < 0;
}
