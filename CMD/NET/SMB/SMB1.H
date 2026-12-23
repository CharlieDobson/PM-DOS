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

/* OPLOCKS (OP56, 2026-12-22).  An open may ask for a batch oplock
   (cl->oplocks, OPEN_ANDX Flags 7, as Microsoft's DOS redirector asks
   one: Windows for Workgroups 3.11, measured), and cl->granted says
   whether the server gave one (OPEN_ANDX's Action bit 15).  While the
   client holds one, nobody else has the file open, and its program's
   reads, writes and locks may be kept at home - which is the
   caller's business, not the engine's.  The server takes an oplock
   back with a BREAK, a LOCKING_ANDX of its own with MID FFFFh
   (MS-CIFS 2.2.4.32), and waits for the answer before it lets the
   other opener in.  The engine reads a break wherever it finds one -
   between the parts of a reply it waits for, or in smb1_poll - and
   answers it with what cl->on_break says: a release (LOCKING_ANDX
   type 02h, level none) carrying the ranges the caller kept at home,
   or a CLOSE of a file whose program has closed it already.  A
   release with ranges, and a CLOSE, are answered: the engine keeps
   their MID (side_mid), passes the answer over as it comes, and tells
   cl->on_side whether it failed.  ONE SUCH ANSWER IS AWAITED AT A
   TIME, beside the request in flight: SESSION_SETUP says MaxMpxCount
   2.  A break that comes while one is awaited waits in brkq, and is
   answered when that one has come.  on_break may not send anything:
   the request it may be called inside of holds sendbuf and recvbuf. */
#define SMB1_BRKLOCKS  64        /* the ranges one release can carry */
#define SMB1_BRKQ      16        /* breaks waiting for their answer */

typedef struct {
    unsigned int   pid;               /* the range's owner, as its lock went */
    uint32_t       start, len;
} smb1_range;

typedef struct {
    unsigned int   fid;               /* in: the file the server asks back */
    unsigned int   tid;               /* in: the tree it is on */
    int            close;             /* out: answer with a CLOSE */
    int            nlocks;            /* out: the ranges the release carries */
    smb1_range     lock[SMB1_BRKLOCKS];
} smb1_break;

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

    /* oplocks (above): set by the caller */
    int            oplocks;           /* the next open asks for one */
    int          ( *ready )( void *ioctx );          /* bytes waiting? no wait */
    void         ( *on_break )( void *ioctx, smb1_break *brk );
    void         ( *on_side )( void *ioctx, unsigned int fid, int failed );
    /* ...and the engine's */
    int            granted;           /* the last open was given one */
    unsigned int   side_mid;          /* an answered answer out: its MID
                                         | 10000h, 0 none */
    unsigned int   side_fid;
    int            brkn;              /* breaks waiting (brkq) */
    unsigned int   brkq_fid[SMB1_BRKQ];
    unsigned int   brkq_tid[SMB1_BRKQ];
    smb1_break     brk;               /* the break being answered */
    uint8_t        brkbuf[4 + 33 + 16 + 2 + 10 * SMB1_BRKLOCKS];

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

/* the MaxMpxCount the next smb1_connect's session setup says (NT LM 0.12):
   1, or 2 for a client that answers oplock breaks - with 1 Windows Server
   2003 grants no oplock at all (OP56, S2.3) */
extern unsigned int smb1_mpx_count;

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

/* FLUSH (05h): the server is asked to put what the open file was given
   on its disk (68h, as Microsoft's DOS redirector sends it).  0, or <0. */
int  smb1_flush( smb1_client *cl, const smb2_fh *fh );

/* Read what the server sent while no request was under way, without
   waiting (cl->ready): its breaks go to brkq, a late reply is passed
   over.  smb1_answer then answers every break in brkq, waiting for the
   answer to one before the next where it must (side_mid).  Both do
   nothing on a broken connection. */
void smb1_poll( smb1_client *cl );
void smb1_answer( smb1_client *cl );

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
