/* ==========================================================================
 * SMB1.H - a small SMB1 client engine for the down-level peers SMB2 does
 * not reach: Win9x/ME, NT4 and Samba in NT1 mode ("NT LM 0.12"), and
 * Windows for Workgroups, LAN Manager 2.x and OS/2 LAN Server (the LAN
 * Manager dialects).
 * ==========================================================================
 * Transport is NetBIOS-over-TCP (port 139): a session request opens the
 * NetBIOS session, then SMB messages ride the 4-byte NBT length header.
 * Authentication is the old LM + NTLMv1 challenge-response (SMBCRYPT's
 * des/lm_hash/desl over the server's 8-byte challenge) - no SPNEGO, no
 * signing, OEM (8-bit) strings.  A LAN Manager server gets the LM
 * response alone, or the password in the clear when it does not encrypt;
 * a share-level server (WfW) takes the password with the share instead of
 * at logon.  Errors are NT status codes, or the DOS error class and code
 * from a LAN Manager server.
 *
 * The engine is transport-agnostic (the same send/recv callbacks as
 * SMB2.H) and answers in the SAME smb2_fh / smb2_dirent shapes, so the
 * kernel redirector (DRV\SMBFS) drives SMB1 and SMB2 through one code
 * path, choosing by the mount's protocol.  C89.
 * ========================================================================== */
#ifndef PMDOS_SMB1_H
#define PMDOS_SMB1_H

#include "smb2.h"       /* smb_send_fn, smb_recv_fn, smb2_fh, smb2_dirent */

#define SMB1_SENDBUF   8192
#define SMB1_RECVBUF   33280     /* a shade over 32K of data + headers */
#define SMB1_TRANSPARM 16        /* the most a TRANS2 reply's parameters total */
#define SMB1_TRANSDATA 16384     /* ...and its data (the MaxDataCount we ask) */

typedef struct {
    smb_send_fn    send;
    smb_recv_fn    recv;
    void          *ioctx;

    unsigned int   tree_id;           /* TID of the connected share */
    unsigned int   uid;               /* UID from session setup */
    unsigned int   mid;               /* next multiplex id */
    unsigned int   req_mid;           /* the request in flight's: its reply
                                         carries the same one */
    uint32_t       capabilities;      /* the server's NEGOTIATE capabilities */
    uint8_t        challenge[8];      /* the server's 8-byte encryption key */
    int            max_buffer;        /* the server's MaxBufferSize */
    int            lm;                /* 1: a LAN Manager dialect was chosen */
    unsigned int   secmode;           /* SecurityMode: 1 user level, 2 encrypt */
    unsigned int   flags2;            /* Flags2 for every request */
    unsigned int   pid;               /* the PID every request carries */
    uint32_t       sesskey;           /* the server's NEGOTIATE SessionKey */
    long           zone;              /* NT dialect: the server's
                                         ServerTimeZone, minutes, UTC = its
                                         local time + zone; 0 otherwise */

    uint32_t       last_status;       /* NTSTATUS of the last response, or
                                         (code << 16) | class from LAN Manager */
    const char    *stage;             /* where we are, for error reports */
    int            broken;            /* the connection failed under a call:
                                         a send or a receive came to nothing */

    uint8_t        sendbuf[SMB1_SENDBUF];
    uint8_t        recvbuf[SMB1_RECVBUF];
    int            recvlen;

    /* a TRANS2 reply put together from every message it came in */
    uint8_t        trparm[SMB1_TRANSPARM];
    uint8_t        trdata[SMB1_TRANSDATA];
} smb1_client;

/* our NetBIOS name, sent as the CALLING name of the session request:
   "PMDOS" unless the program sets it (SMBFS takes TCPIP.SYS /NAME=) */
extern char smb1_calling[16];

/* the VcNumber the next smb1_connect's session setup says: 0 for the first
   logon to a server, 1 for another to the same one (0 tells Windows Server
   2003 the client has restarted, and it ends the client's other connections) */
extern unsigned int smb1_vc_number;

/* Open the NetBIOS session, negotiate (NT LM 0.12, else a LAN Manager
   dialect), authenticate and tree-connect \\server\share.  The TCP
   connection must be made already.  On a share-level server 'password'
   is the share's.  0 on success, <0 on failure (cl->stage /
   cl->last_status say what). */
int  smb1_connect( smb1_client *cl, smb_send_fn send, smb_recv_fn recv, void *ioctx,
                   uint32_t seed,
                   const char *server, const char *share,
                   const char *user, const char *password, const char *domain );

/* List 'dir' (share-relative, backslash, "" = the share root); 'emit' is
   called for each entry.  The directory is searched whole (FIND_FIRST2 +
   FIND_NEXT2 looped here).  0, or <0 on failure. */
int  smb1_list_dir( smb1_client *cl, const char *dir, const char *pattern,
                    void ( *emit )( void *user, const smb2_dirent *entry ),
                    void *user );

/* Open/create a file by share-relative path.  'write' asks for write
   access; 'disposition' is the SMB2 value the redirector already uses:
   1 FILE_OPEN (must exist), 2 FILE_CREATE (must not exist), 3
   FILE_OPEN_IF (open or create), 4 FILE_OVERWRITE (truncate, must exist),
   5 FILE_OVERWRITE_IF (create or truncate).  Fills 'fh' (FID in
   file_id[0..1]). */
int  smb1_open_disp( smb1_client *cl, const char *path, int write,
                     uint32_t disposition, smb2_fh *fh );

/* The same, as a DOS open asks it: 'mode' is DOS's open mode byte, which
   goes to the server as OPEN_ANDX's AccessMode just as it came, as
   Microsoft's DOS redirector sends it (Windows for Workgroups 3.11,
   measured 2026-12-13) - but an FCB's sharing (7), which AccessMode has
   no room for, goes as compatibility mode.  'attrs' are the DOS
   attributes a file the open makes is given (FileAttributes); 0 a plain
   file.  smb1_open_disp asks compatibility mode. */
int  smb1_open_dos( smb1_client *cl, const char *path, unsigned int mode,
                    unsigned int attrs, uint32_t disposition, smb2_fh *fh );

int  smb1_read( smb1_client *cl, const smb2_fh *fh, uint32_t off_lo, uint32_t off_hi,
                uint8_t *buf, int len );
int  smb1_write( smb1_client *cl, const smb2_fh *fh, uint32_t off_lo, uint32_t off_hi,
                 const uint8_t *buf, int len );
/* the open file ends at off_lo:off_hi (a core WRITE of nothing there) */
int  smb1_set_eof( smb1_client *cl, const smb2_fh *fh, uint32_t off_lo, uint32_t off_hi );
int  smb1_close_file( smb1_client *cl, const smb2_fh *fh );

/* CLOSE with its LastWriteTime filled from a DOS date and time (date 0:
   a plain close), which is how DOS's 5701h reaches the server */
int  smb1_close_dated( smb1_client *cl, const smb2_fh *fh, unsigned int date, unsigned int time );

/* LOCKING_ANDX: lock (unlock 0) or unlock (1) 'len' bytes from 'start' of
   the open file for 'pid', which is the lock's owner at the server and the
   request's PID.  No wait.  0, or <0 with the server's status in
   last_status (LCK, 2026-12-21). */
int  smb1_lock( smb1_client *cl, const smb2_fh *fh, unsigned int pid,
                uint32_t start, uint32_t len, int unlock );

/* a DOS date and time as a FILETIME, with no time zone: every time this
   engine gives is the server's local time already, and SMBFS moves an
   SMB2 server's UTC ones itself (smb1_ft_shift) */
void smb1_dos_filetime( unsigned int date, unsigned int time, uint32_t *lo, uint32_t *hi );

/* a FILETIME moved by 'minutes' (either way); 0, "no time", stays 0 */
void smb1_ft_shift( uint32_t *lo, uint32_t *hi, long minutes );

int  smb1_delete( smb1_client *cl, const char *path );
int  smb1_mkdir( smb1_client *cl, const char *path );
int  smb1_rmdir( smb1_client *cl, const char *path );
int  smb1_rename( smb1_client *cl, const char *oldpath, const char *newpath );

/* SET_INFORMATION: 'path' gets DOS attributes 'attr' (read-only, hidden,
   system, archive, and the directory bit a directory already has); its
   time is left alone.  0, or <0. */
int  smb1_setattr( smb1_client *cl, const char *path, unsigned int attr );

/* 0 when 'path' is a directory (CHECK_DIRECTORY), <0 otherwise. */
int  smb1_isdir( smb1_client *cl, const char *path );

/* The share's size (SMB2.H's smb_fs_size): TRANS2 QUERY_FS_INFORMATION's
   64-bit SMB_QUERY_FS_SIZE_INFO from an NT server, else the core
   QUERY_INFORMATION_DISK's 16-bit counts.  0, or <0. */
int  smb1_fs_size( smb1_client *cl, smb_fs_size *fs );

/* Connect one more share on a connection smb1_connect made: the new TID is
   left in cl->tree_id.  0, or <0.  smb1_disconnect ends cl->tree_id's. */
int  smb1_tree_connect( smb1_client *cl, const char *server, const char *share,
                        const char *password );

void smb1_disconnect( smb1_client *cl );

const char   *smb1_stage( const smb1_client *cl );
uint32_t      smb1_status( const smb1_client *cl );

#endif /* PMDOS_SMB1_H */
