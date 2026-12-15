/* ==========================================================================
 * SMBSRV.H - a small SMB1 (CIFS, "NT LM 0.12") file server, so PM-DOS can
 * SHARE its files with down-level peers (and with the PM-DOS SMB1 client).
 * ==========================================================================
 * The protocol core (SMBSRV.C) is transport- and filesystem-agnostic: it
 * drives the SMB conversation over the same smb_send_fn / smb_recv_fn
 * callbacks the clients use, and does every file operation through a
 * srv_vfs vtable.  Two back ends plug in: INT 21h on PM-DOS (SMBSRV.EXE)
 * and the C runtime on the host (SMBSRVHOST.EXE, for proving).
 *
 * It speaks NT LM 0.12 with OEM (8-bit) names and NT status, or a LAN
 * Manager dialect (Windows for Workgroups, LAN Manager 2.x) with DOS
 * error codes, accepts any client (one share, the configured directory),
 * and serves OPEN/READ/WRITE_ANDX, CLOSE, TRANS2 FIND_FIRST2/FIND_NEXT2,
 * the classic DELETE / RENAME / CREATE and DELETE DIRECTORY, the file
 * information, directory check, disk space, seek and lock commands a DOS
 * redirector sends, TREE (dis)connect, LOGOFF and ECHO.  C89.
 * ========================================================================== */
#ifndef PMDOS_SMBSRV_H
#define PMDOS_SMBSRV_H

#include "smb2.h"       /* smb_send_fn, smb_recv_fn */

/* SEARCH (0x81) searches a client may have going at once: a DOS client
   keeps one open for each level of a tree it walks (DIR /S, DELTREE) */
#define SRV_SEARCHES 8

/* TRANS2 searches (FIND_FIRST2, each with its SID) a client may have
   going at once: a client walking a tree keeps one open for each level
   whose directory needs more than one answer */
#define SRV_FINDS 8

/* the most listings the core keeps open at once: one for each TRANS2
   search and each SEARCH slot */
#define SRV_ITERS ( SRV_FINDS + SRV_SEARCHES )

/* one directory entry a back end hands back during a listing */
typedef struct {
    char          name[260];        /* OEM ASCIIZ, the on-disk name */
    uint32_t      attr;             /* FILE_ATTRIBUTE_* (low bits = DOS attr) */
    uint32_t      size;             /* bytes (low 32) */
    uint32_t      ft_lo, ft_hi;     /* LastWriteTime as a Windows FILETIME */
    unsigned int  dosdate, dostime; /* ...and as a DOS date and time */
} srv_dirent;

/* the filesystem back end.  Paths are share-relative, backslash-separated,
   with a leading backslash ("\" is the share root); the back end joins them
   with its own root and may reject "..".  A handle is a small non-negative
   int the back end chooses.  A failure is negative: minus DOS's error code
   where the back end knows it (2 no such file, 3 no such path, 4 too many
   open files, 5 refused, 80 the file is there), else -1.  vopen's dispo is
   NT's CreateDisposition: 1 open, 2 create only a new file, 3 open or
   create, 4 empty only a file that is there, 5 create or empty; its
   *action is 1 opened, 2 created, 3 emptied. */
typedef struct {
    int   ( *vopen )( void *ctx, const char *path, int write, int dispo,
                      uint32_t *size, int *action );
    int   ( *vread )( void *ctx, int h, uint32_t off, void *buf, int len );
    int   ( *vwrite )( void *ctx, int h, uint32_t off, const void *buf, int len );
    void  ( *vclose )( void *ctx, int h );
    /* a listing's iterator: NULL if the dir is missing.  Up to SRV_ITERS
       are open at once, each with a place of its own (a search is kept
       open between a client's requests); vfindclose ends one */
    void *( *vfindopen )( void *ctx, const char *dir );
    int   ( *vfindnext )( void *ctx, void *it, srv_dirent *de ); /* 1 got one, 0 done */
    void  ( *vfindclose )( void *ctx, void *it );
    int   ( *vmkdir )( void *ctx, const char *path );       /* 0 ok, or negative (above) */
    int   ( *vrmdir )( void *ctx, const char *path );
    int   ( *vunlink )( void *ctx, const char *path );
    /* what a DOS client's redirector asks besides (0 ok, negative not):
       vstat fills attr, size and the dates of a file or directory ("\" is
       the share root); vfstat the size and dates of an open file */
    int   ( *vstat )( void *ctx, const char *path, srv_dirent *de );
    int   ( *vrename )( void *ctx, const char *from, const char *to );
    int   ( *vsetattr )( void *ctx, const char *path, unsigned int attr );
    int   ( *vfstat )( void *ctx, int h, srv_dirent *de );
    int   ( *vsettime )( void *ctx, int h, unsigned int dosdate, unsigned int dostime );
    int   ( *vdisk )( void *ctx, uint32_t *units, uint32_t *avail,
                      uint32_t *unitsize );                 /* allocation units */
} srv_vfs;

/* Serve one connected client to the end (its disconnect).  'sharename' is
   reported on tree-connect; the back end's ctx carries the served root. */
/* the server's name in SESSION_SETUP's answer: "PMDOS" unless the program
   sets it (SMBSRV.EXE takes TCPIP.SYS /NAME=) */
extern char smbsrv_name[16];

void smbsrv_serve( smb_send_fn send, smb_recv_fn recv, void *ioctx,
                   const srv_vfs *fs, void *fsctx, const char *sharename );

#endif /* PMDOS_SMBSRV_H */
