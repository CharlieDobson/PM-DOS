/*
 * RTALLOC.C - allocations that do not come back empty (RT.H): xalloc,
 * and what is built on it.  When the heap has nothing left, xalloc asks
 * the program to give something back (mem_reclaim) and tries again;
 * when there is nothing to give, out_of_memory says so, and a program
 * whose out_of_memory returns is ended here with exit code 8.
 */
#include "rt.h"

void *xalloc( unsigned int size )
{
    void *ptr;

    while ( (ptr = try_alloc( size )) == NULL ) {
        if ( !mem_reclaim() ) {         /* nothing left to give back */
            out_of_memory();
            sys_exit( 8 );
        }
    }
    return ptr;
}

/* vec_grow that does not come back empty, the way xalloc does not */
void *vec_xgrow( void *vec, unsigned int used, unsigned int *cap, unsigned int item_size,
                 unsigned int step )
{
    void *fresh;

    while ( (fresh = vec_grow( vec, used, cap, item_size, step )) == NULL ) {
        if ( !mem_reclaim() ) {
            out_of_memory();
            sys_exit( 8 );
        }
    }
    return fresh;
}

void *xzalloc( unsigned int size )
{
    void *ptr = xalloc( size );

    mem_set( ptr, 0, size );
    return ptr;
}

char *str_dup( const char *str )
{
    return str_cpy( (char *)xalloc( str_len( str ) + 1 ), str );
}

/* "C:\" + "X" -> "C:\X",  "C:\A" + "X" -> "C:\A\X" */
char *path_dup( const char *dir, const char *name )
{
    unsigned int len = str_len( dir );
    char *path = (char *)xalloc( len + str_len( name ) + 2 );

    str_cpy( path, dir );
    if ( len == 0 || path[len - 1] != '\\' ) {
        path[len++] = '\\';
    }
    str_cpy( path + len, name );
    return path;
}
