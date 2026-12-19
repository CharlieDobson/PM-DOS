/*
 * STRLIST.H - a list of names that grows, for the file boxes: EDIT's
 * and QBASIC's Open and Save As, and FBOX.C's.  Each name is a copy
 * the list owns.
 */
#ifndef STRLIST_H
#define STRLIST_H

typedef struct {
    char **item;
    int    count, cap;
    int    limit;               /* the most names the list takes; 0 for no limit */
} STRLIST;

void sl_free( STRLIST *list );                      /* the names go; the limit stays */
int  sl_add( STRLIST *list, const char *text );     /* 0: no memory, or the limit reached */
void sl_sort( STRLIST *list, int (*before)( const char *lhs, const char *rhs ) );
int  sl_edit_order( const char *lhs, const char *rhs );    /* EDIT's and QBASIC's order */

#endif
