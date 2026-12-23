/* ==========================================================================
 * SMB2.H - a small SMB2/3 client engine: connect, authenticate (NTLMv2),
 * tree-connect and list a directory.  Transport-agnostic (send/recv
 * callbacks, like the TLS core), so the same engine is proved on the host
 * over Winsock and then run on PM-DOS over SOCKLIB.  C89.
 * ==========================================================================
 * Dialects offered: 2.0.2, 2.1, 3.0, 3.0.2, 3.1.1 - the server picks.  Auth
 * is raw NTLMSSP/NTLMv2 (no SPNEGO wrapper, which Windows accepts).  This
 * first cut does not sign; it is for a server that does not require signing.
 * ========================================================================== */
#ifndef PMDOS_SMB2_H
#define PMDOS_SMB2_H

#include <stdint.h>

/* blocking transport: send writes all 'len' (returns len, or <0); recv reads
   up to 'len' (returns >0 bytes, 0 on close, <0 on error). */
typedef int ( *smb_send_fn )( void *ctx, const uint8_t *buf, int len );
typedef int ( *smb_recv_fn )( void *ctx, uint8_t *buf, int len );

/* ONE WRITE OF 16K AND ONE READ OF 32K A TURN OF THE WIRE (2026-12-14).
   The buffers were 4096 and 32768: a write moved 3,968 bytes, so a 32K
   DOS write took 9 signed requests and answers and 1 MB took 265, and a
   32K read took two, the second for 512 bytes.  The 128 and 512 over
   are the headers'.  smb1_client is still the larger of the two in
   SMBFS's union, so a connection takes no more memory */
#define SMB2_SENDBUF   ( 16384 + 128 )
#define SMB2_RECVBUF   ( 32768 + 512 )

typedef struct {
    smb_send_fn    send;
    smb_recv_fn    recv;
    void          *ioctx;

    uint32_t       seed;                /* PRNG state for challenges/GUID */
    uint32_t       msgid_lo, msgid_hi;  /* next MessageId */
    uint8_t        session_id[8];
    uint32_t       tree_id;
    int            dialect;             /* negotiated DialectRevision */
    int            signing_required;
    uint32_t       systime_lo, systime_hi; /* the server's clock as its
                                           NEGOTIATE answer gave it: UTC, a
                                           FILETIME; 0 when it said none */
    uint32_t       max_read, max_write; /* the most one READ, one WRITE */
    uint32_t       max_trans;           /* ...and one QUERY_DIRECTORY may
                                           move: the NEGOTIATE answer's */

    /* signing: the pre-auth hash (3.1.1), the keys, and the mode */
    uint8_t        preauth[64];
    uint8_t        session_key[16];     /* ExportedSessionKey */
    uint8_t        signing_key[16];
    int            signing_mode;        /* 0 none, 2 HMAC-SHA256, 3 AES-CMAC */
    int            signing_active;
    int            verify_replies;      /* every answer's signature is checked
                                           (a signed session, not a guest's) */

    /* raw NTLM messages, kept for the MIC */
    uint8_t        ntlm_negotiate[64];
    int            ntlm_negotiate_len;
    uint8_t        ntlm_challenge[1024];
    int            ntlm_challenge_len;

    uint8_t        sendbuf[SMB2_SENDBUF];
    uint8_t        recvbuf[SMB2_RECVBUF];
    int            recvlen;

    uint32_t       last_status;         /* NTSTATUS of the last response */
    const char    *stage;               /* where we are, for error reports */
    int            smb1_only;           /* the opening was answered in SMB1 */
    int            broken;              /* the connection failed under a call:
                                           a send or a receive came to nothing */
} smb2_client;

/* Connect TCP must already be done; these drive the SMB2 conversation over
   the callbacks.  Return 0 on success, <0 on failure (cl->stage and
   cl->last_status say what and where). */
int  smb2_connect( smb2_client *cl, smb_send_fn send, smb_recv_fn recv, void *ioctx,
                   uint32_t seed,
                   const char *server, const char *share,
                   const char *user, const char *password, const char *domain );

/* Call 'emit' for each directory entry under the connected share root. */
int  smb2_list( smb2_client *cl, const char *pattern,
                void ( *emit )( void *user, const char *name, int isdir, uint32_t size ),
                void *user );

/* A richer directory entry, for a redirector that needs the DOS stamp and
   attribute byte as well as the name.  'name' is the server's name with
   its UTF-16LE truncated to bytes (ASCII in practice); 'attr' is the
   Windows FILE_ATTRIBUTE_* word (its low bits are the DOS ones); the
   times are Windows FILETIME (100ns since 1601). */
typedef struct {
    char          name[260];
    char          short_name[14];       /* the server's 8.3 name for it, ""
                                           when it has none (or name is 8.3) */
    uint32_t      attr;
    uint32_t      size_lo, size_hi;
    uint32_t      wtime_lo, wtime_hi;    /* LastWriteTime */
} smb2_dirent;

/* List 'dir' (share-relative, backslash, no leading slash; "" = the share
   root), calling 'emit' for each entry.  'pattern' is the server-side
   match ("*" for all; a redirector matches DOS wildcards itself).  The
   directory handle is opened and closed here.  0, or <0 on failure. */
int  smb2_list_dir( smb2_client *cl, const char *dir, const char *pattern,
                    void ( *emit )( void *user, const smb2_dirent *entry ),
                    void *user );

/* An open remote file: the SMB2 FileId and the size the CREATE reported. */
typedef struct {
    uint8_t       file_id[16];
    uint32_t      size_lo, size_hi;
    uint32_t      attr;                 /* FILE_ATTRIBUTE_* from the CREATE */
    uint32_t      wtime_lo, wtime_hi;   /* LastWriteTime, a FILETIME; 0 when
                                           the server did not say */
    uint32_t      action;               /* what the open did, as DOS's 6Ch
                                           says it: 1 opened, 2 created, 3
                                           emptied; 0 not said */
} smb2_fh;

/* Open/create a file (not the share root) by its share-relative path
   (backslash-separated, no leading backslash).  'write' asks for write
   access; 'create' creates it if absent (else it must exist).  0 and fills
   'fh', or <0. */
int  smb2_open_file( smb2_client *cl, const char *path, int write, int create, smb2_fh *fh );

/* The same, but with the SMB2 CreateDisposition spelled out: 1 FILE_OPEN
   (must exist), 2 FILE_CREATE (must not exist), 3 FILE_OPEN_IF (open or
   create), 4 FILE_OVERWRITE (truncate, must exist), 5 FILE_OVERWRITE_IF
   (create or truncate-to-empty).  A redirector uses 5 for a DOS create. */
int  smb2_open_disp( smb2_client *cl, const char *path, int write,
                     uint32_t disposition, smb2_fh *fh );

/* The same, as a DOS open asks it.  'mode' is DOS's open mode byte: the
   access in bits 0-2 (0 read, 1 write, 2 both) and the sharing in bits
   4-6 (0 compatibility, 1 deny all, 2 deny write, 3 deny read, 4 deny
   none, 7 an FCB's).  'attrs' are the DOS attributes (read-only, hidden,
   system, archive) a file the open makes is given; 0 a plain file.  The
   sharing is given as ShareAccess the way a Windows server takes a DOS
   client's SMB1 OPEN_ANDX (MS-CIFS, behavior note 297): deny all none, deny
   write FILE_SHARE_READ, deny read FILE_SHARE_WRITE, deny none both.
   Compatibility mode and an FCB's are both too, and not as that note
   takes them (deny read for a data file): SMB2 has no compatibility
   mode, and one program's two compatibility opens of a file both work
   on MS-DOS 6.22 (measured 2026-12-13).  What compatibility mode means
   among one machine's own opens, SMBFS judges before it sends one
   (DRV\SMBFS\SMBFS.C, clash_here).  smb2_open_disp shares with DELETE as
   well. */
int  smb2_open_dos( smb2_client *cl, const char *path, unsigned int mode,
                    unsigned int attrs, uint32_t disposition, smb2_fh *fh );

/* Read/write at an absolute 64-bit offset.  Return bytes moved; a read of 0
   is end of file; <0 is an error. */
int  smb2_read( smb2_client *cl, const smb2_fh *fh, uint32_t off_lo, uint32_t off_hi,
                uint8_t *buf, int len );
int  smb2_write( smb2_client *cl, const smb2_fh *fh, uint32_t off_lo, uint32_t off_hi,
                 const uint8_t *buf, int len );

/* The open file ends at off_lo:off_hi, cut or stretched (DOS's write of
   nothing).  0, or <0. */
int  smb2_set_eof( smb2_client *cl, const smb2_fh *fh, uint32_t off_lo, uint32_t off_hi );

/* Close a file opened with smb2_open_file. */
int  smb2_close_file( smb2_client *cl, const smb2_fh *fh );

/* LOCK: an exclusive lock (unlock 0) that does not wait, or an unlock (1),
   of 'len' bytes from 'start' of the open file.  0, or <0 with the
   server's status in last_status (LCK, 2026-12-21). */
int  smb2_lock( smb2_client *cl, const smb2_fh *fh, uint32_t start, uint32_t len, int unlock );

/* FLUSH: the server is asked to put what the open file was given on its
   disk (68h, as smb1_flush).  0, or <0 with the server's status in
   last_status (OPF56, 2026-12-23). */
int  smb2_flush( smb2_client *cl, const smb2_fh *fh );

/* ...and give it a last write time on the way: SET_INFO on the open handle
   with the FILETIME ft_lo/ft_hi, then CLOSE (both 0: a plain close).  What
   DOS's 5701h set reaches the server this way. */
int  smb2_close_dated( smb2_client *cl, const smb2_fh *fh, uint32_t ft_lo, uint32_t ft_hi );

/* Close 'old' and open 'path' with 'disposition', as smb2_close_file and
   smb2_open_disp would, in one compound request (one turn of the wire).
   0 and fills 'fh', or <0 with last_status the open's. */
int  smb2_reopen( smb2_client *cl, const smb2_fh *old, const char *path, int write,
                  uint32_t disposition, smb2_fh *fh );

/* ...and as smb2_open_dos opens: 'mode' and 'attrs' as there. */
int  smb2_reopen_dos( smb2_client *cl, const smb2_fh *old, const char *path,
                      unsigned int mode, unsigned int attrs, uint32_t disposition,
                      smb2_fh *fh );

/* Delete a file, make a directory, remove an (empty) directory.  Each is
   a CREATE with the right options (delete-on-close, or FILE_CREATE of a
   directory) and a close.  0, or <0 on failure. */
int  smb2_delete( smb2_client *cl, const char *path );
int  smb2_mkdir( smb2_client *cl, const char *path );
int  smb2_rmdir( smb2_client *cl, const char *path );
int  smb2_rename( smb2_client *cl, const char *oldpath, const char *newpath );

/* SET_INFO FileBasicInformation: 'path' gets DOS attributes 'attr'
   (read-only, hidden, system, archive, and the directory bit a directory
   already has); its times are left alone.  0, or <0. */
int  smb2_setattr( smb2_client *cl, const char *path, unsigned int attr );

/* 0 when 'path' (share-relative, "" = the root) is a directory, <0 when it
   is a file or is not there. */
int  smb2_isdir( smb2_client *cl, const char *path );

/* The share's size, in the server's own allocation units: 64-bit counts,
   since a share is routinely larger than 32 bits of bytes. */
typedef struct {
    uint32_t      total_lo, total_hi;   /* allocation units in all */
    uint32_t      free_lo, free_hi;     /* units the user may still fill */
    uint32_t      sec_per_unit;         /* sectors per allocation unit */
    uint32_t      bytes_per_sec;
} smb_fs_size;

/* Fill 'fs' from the server.  0, or <0 when it would not say. */
int  smb2_fs_size( smb2_client *cl, smb_fs_size *fs );

/* Connect one more share on the session smb2_connect made: the new TreeId
   is left in cl->tree_id.  0, or <0.  smb2_tree_disconnect ends that tree
   alone; smb2_disconnect ends cl->tree_id's and logs the session off. */
int  smb2_tree_connect( smb2_client *cl, const char *server, const char *share );
void smb2_tree_disconnect( smb2_client *cl );

void smb2_disconnect( smb2_client *cl );

int  smb2_dialect( const smb2_client *cl );     /* negotiated DialectRevision */
const char *smb2_stage( const smb2_client *cl );
uint32_t smb2_status( const smb2_client *cl );
int  smb2_smb1_only( const smb2_client *cl );   /* 1: the server speaks SMB1 alone */

#endif /* PMDOS_SMB2_H */
