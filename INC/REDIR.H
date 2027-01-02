/*
 * REDIR.H - the contract between the kernel's network-drive branches
 * and an NDTF_REDIR driver (DRV\SMBFS).
 *
 * The native kernel has no redirector and no CDS (ISO9660.INC says
 * why): a drive letter is a volume, and which filesystem it is is the
 * two-valued vol_fs (FS_FAT, FS_ISO) - now three, with FS_NET.  A net
 * letter's files are on an SMB server, so the file functions that take
 * a path or a handle test the letter first (NET_DRV_TYPE in its
 * drv_tbl row) and, when it is a net one, fill the block below and call
 * the one loaded NDTF_REDIR driver's CALL entry: EBX = a REDIR_*
 * function, EDI -> the block, ECX = its length.  The driver does the
 * SMB2/3 conversation (CMD\NET\SMB) over the TCP/IP stack it reaches
 * through NDS_SOCKCALL, and answers in the block's out fields.
 *
 * The driver's nd_call returns 0 whenever the request was carried out
 * at all - success AND an ordinary "file not found"; `status` holds the
 * DOS result (0, or an ERR_* the kernel puts in AX).  It returns an
 * ERR_* itself only when the call could not be made (no session).
 *
 * Every number here is INC\REDIR.INC's; a change there is a change
 * here.  Needs INC\NDRV.H before it for uint8_t/uint16_t/uint32_t.
 */
#ifndef REDIR_H
#define REDIR_H

/* THE FUNCTIONS - EBX for the driver's CALL entry */
#define REDIR_MOUNT      1     /* connect + authenticate + tree-connect */
#define REDIR_UMOUNT     2     /* drop the session for this drive */
#define REDIR_FINDFIRST  3     /* list a directory; answer the first match */
#define REDIR_FINDNEXT   4     /* the next match of the cached listing */
#define REDIR_OPEN       5     /* open (and optionally create) a file */
#define REDIR_READ       6     /* read count bytes at pos into bufptr */
#define REDIR_WRITE      7     /* write count bytes at pos from bufptr */
#define REDIR_CLOSE      8     /* close an open handle */
#define REDIR_INFO       9     /* the share's size, for 36h and 7303h - see below */
#define REDIR_DELETE     10    /* delete a file */
#define REDIR_MKDIR      11    /* make a directory */
#define REDIR_RMDIR      12    /* remove an empty directory */
#define REDIR_RENAME     13    /* rename/move within the share: path -> share */
#define REDIR_ISDIR      14    /* is path a directory?  status 0, or ERR_NOPATH */
#define REDIR_GETATTR    15    /* path's DOS attribute byte, in attr, for 4300h */
#define REDIR_CHDIR      16    /* make path the drive's current directory (3Bh);
                                  spare 1: LFN=OFF, its 8.3 form within 63 */
#define REDIR_GETCWD     17    /* the current directory -> path (47h spare 1, 8.3;
                                  7147h spare 0, long) */
#define REDIR_CANON      18    /* path as truename gives it -> path (60h spare 0,
                                  8.3; 7160h CL=2 spare 1, long) */
#define REDIR_PWL        19    /* the password list: bufptr -> a pwl_req of
                                  count bytes (below), status in the pwl_req */
#define REDIR_SETATTR    20    /* path's read-only, hidden, system and archive
                                  bits from attr, for 4301h */
#define REDIR_UNC        21    /* the drive's "\\server\share" -> path: what
                                  PMNET.DRV shows Windows for the letter;
                                  the two names in server and share too,
                                  and result 1 when the connection is down
                                  (the next request makes it again), 0 when
                                  not.  The server is not asked */
#define REDIR_LOCK       22    /* 5Ch: lock (spare 0) or unlock (spare 1) count
                                  bytes from pos_lo of an open handle, for
                                  owner - see below */
#define REDIR_ENDED      23    /* owner has ended: every lock it still holds
                                  goes (no drive) */
#define REDIR_VMEND      24    /* a Windows box has ended (PMDOS.386), the
                                  one owner's high word names: every lock
                                  its programs hold goes and every file it
                                  opened is closed (no drive; LK53) */
#define REDIR_COMMIT     25    /* 68h of an open handle (handle != 0): what
                                  the driver keeps of the file goes to the
                                  server and the server is asked to write
                                  the file to its disk.  handle 0: every
                                  handle's kept writes go out (0Dh, a
                                  program's end).  Status 0, or 59 when an
                                  earlier write was lost (OP56) */

/* REDIR_LOCK AND REDIR_ENDED (LCK, 2026-12-21).  A share's locks are the
   server's, as under Microsoft's redirector: a lock is the owner's,
   through that handle, and a read, a write or a lock of the range through
   another handle, or by another owner, is status 33 (ERR_LOCKVIOL); an
   unlock must name a lock the owner took through the handle, exactly, or
   it is 33 too; so is a lock or an unlock of 0 bytes, and no server is
   asked (LK53).  A close lets the handle's locks go, and REDIR_ENDED the
   owner's on every handle - a child's on a handle it inherited.  Status 36
   when the driver's table of locks is full.  `owner` is filled in for
   every op (0: nobody's): the kernel's cur_own, or for a program in a
   Windows box 80000000h | (its machine's User_ID << 16) | its PSP.  A
   driver older than these answers ERR_FUNC, and the kernel and RMDOS then
   lock as they did before. */

/* THE DRIVER KEEPS EACH DRIVE'S CURRENT DIRECTORY, and a path that does
   not start with a backslash is taken from it.  Every path handed over is
   share-relative, "X:" taken off.  The answers of GETCWD and CANON have
   no leading backslash.  A FINDFIRST with spare 1 is 714Eh's: the pattern
   is matched against long names as well, and each entry's long name comes
   back in path. */

/* REDIR_OPEN: count = DOS's open mode, the access in bits 0-3 (0 read, 1
   write, 2 both, 3 reads and does not write; 4-15 are 12) and the
   sharing in bits 4-6 (0 compatibility, 1 deny
   all, 2 deny write, 3 deny read, 4 deny none, 7 an FCB's; 3Ch and 5Bh
   are 02h, compatibility for both), spare = what to do: 0 open a file
   that is there, 1 create or empty it, 2 open or create it, 3 create it
   only if it is not there (5Bh; status 80 when it is), 4 empty it only
   if it is there.  attr, in: the attributes a file the open makes is
   given (read-only, hidden, system, archive).  result = what was done,
   as 6Ch says it: 1 opened, 2 created, 3 emptied (0 when the server did
   not say).  status 32 when the file is open elsewhere in a way the
   sharing will not have, or that will not have it.  Spare 3 and 4 and
   the result since 2026-11-26; the sharing and attr since 2026-12-13,
   when count was the access alone.  REDIR_NOOPLOCK in count (since
   2026-12-23): ask the server for no oplock.  The kernel sets the bit for
   a MOUNT image on a share (IMAGE.INC, img_netopen), which stays open as
   long as the letter is mounted. */
#define REDIR_NOOPLOCK   0x100UL

/* REDIR_MOUNT: time_date, in = the DOS clock (0: none), by which the
   driver shows an SMB2 server's UTC times in this machine's zone. */

/* REDIR_INFO answers in the server's own allocation units, which the
   kernel fits to whichever call asked: size_lo/size_hi = the units in all
   (64 bits), pos_lo/pos_hi = the units still free, count = sectors per
   unit, result = bytes per sector.  status is not 0 when the server
   would not say. */

/* PMDOS.386 sends REDIR_* ops and redir_req blocks through the bridge,
   with its own copy of the numbers and the layout: a change to them means
   updating CMD\PMDOS386\pmdos386.asm too (the note above BRG_SIGVAL in
   INC\PMDOS.INC says what an older PMDOS.386 does then). */

/* RESUMABLE EXECUTION, for the WfW bridge (PMDOS.386).  The native kernel
   calls a REDIR_* op and it runs to completion, because its socket waits
   spin with interrupts on and the tick pumps the stack between polls.  The
   bridge cannot: its window runs with interrupts off, so a spin there would
   hang.  So the bridge ORs REDIR_RESUME into the op and polls: the driver
   runs the op on a worker fibre that yields whenever a socket wait has no
   data yet, answering REDIR_PENDING in `status`; the caller lets Windows run
   (where the tick and the card interrupt advance the parked stack) and calls
   again with the same op until `status` is no longer REDIR_PENDING.  One op
   is resumable at a time, which is all a redirector ever has outstanding. */
#define REDIR_RESUME   0x1000  /* OR into the op: run resumably on the fibre */
#define REDIR_PENDING  0xFF    /* status: not finished this slice; poll again */

/* A REDIR_MOUNT that fails says where: `count` = a MNT_* step and
   `result` = the server's status for it (an NTSTATUS, or LAN Manager's
   (code << 16) | class), 0 when the server never answered.  NET USE on
   the 5x86 against a real server said only "could not be made"
   (2026-11-01). */
#define MNT_NONAME     1       /* the server's name was not found */
#define MNT_CONNECT    2       /* nothing answered on TCP port 445 or 139 */
#define MNT_DIALECT    3       /* no SMB dialect agreed (negotiate) */
#define MNT_NETBIOS    4       /* the NetBIOS session was refused (port 139) */
#define MNT_LOGON      5       /* the user was not accepted (session setup) */
#define MNT_SHARE      6       /* the share was refused (tree connect) */
#define MNT_NODRIVER   7       /* no redirector driver is loaded (kernel) */
#define MNT_MEMORY     8       /* the driver had no memory for the session */
#define MNT_NOSAVED    9       /* NUF_SAVED, and the unlocked password list has
                                  no password for that domain or server */

/* THE REQUEST BLOCK - fixed layout, shared with INC\REDIR.INC.  All the
   uint32_t fields first so the offsets are easy to fill from assembly. */
typedef struct {
    uint32_t op;             /* REDIR_* (also in EBX) */
    uint32_t drive;          /* the net drive, 0 = A */
    uint32_t handle;         /* in/out: the driver's open-file handle */
    uint32_t status;         /* out: 0, or a DOS error (PMDOS.INC ERR_*) */
    uint32_t pos_lo, pos_hi; /* in: the byte offset for read/write */
    uint32_t count;          /* in: bytes for read/write; FINDNEXT: the index */
    uint32_t result;         /* out: bytes moved / new handle / listing id */
    uint32_t size_lo, size_hi; /* out: file size (OPEN) or entry size (FIND);
                                in, for WRITE: size_lo is what is left of the
                                caller's call from this request on, 0 when the
                                request is the whole call - the range a lock
                                is asked about over (RMNET2.INC, n2_rwtrip) */
    uint32_t attr;           /* out: the entry's DOS attribute byte; in, for
                                OPEN: a create's attributes */
    uint32_t time_date;      /* out: (date << 16) | time, DOS format; in, for
                                CLOSE: the date 5701h set, which the server
                                is given (0 = none, the server's own); in,
                                for MOUNT: the DOS clock */
    uint32_t bufptr;         /* in: flat data buffer for READ/WRITE */
    uint32_t gen;            /* in: the listing id for FINDNEXT */
    uint32_t owner;          /* in: whose call it is, 0 nobody's (REDIR_LOCK);
                                was freeclus, which no op used, until LCK */
    uint32_t spare;
    char     path[260];      /* in: share-relative path (dir, for FIND; old name for RENAME) */
    char     pattern[16];    /* in: the DOS wildcard pattern, for FINDFIRST */
    char     name[16];       /* out: the entry's 8.3 name, ASCIIZ (FIND) */
    char     server[64];     /* in, for MOUNT */
    char     share[80];      /* in, for MOUNT; also RENAME's new name (a DOS path fits) */
    char     user[64];
    char     pass[64];
    char     domain[64];
} redir_req;

/* 21h/F1h AL=27h - NET USE, for a native NET.EXE.  EAX bits 16-23 =
   NETUSE_*, EDI -> a netuse_req the kernel has checked, ECX = its
   length.  The kernel marks the drv_tbl row and drives REDIR_MOUNT /
   REDIR_UMOUNT; the program never touches the driver itself. */
#define NETUSE_MAP    0      /* map req.drive to \\server\share */
#define NETUSE_UNMAP  1      /* unmap req.drive */
#define NETUSE_QUERY  2      /* fill req from req.drive: flags, and for a
                                net drive server and share (REDIR_UNC);
                                both "" from a kernel before 2026-12-27 */
#define NETUSE_PWL    3      /* the password list: EDI -> a pwl_req (below),
                                ECX = its size; the kernel hands the whole
                                block to the redirector (REDIR_PWL) */

#define NUF_INUSE     0x01   /* QUERY: the drive is a mapped net drive */
#define NUF_SMB1      0x02   /* MAP: use the down-level SMB1 client, not SMB2 */
#define NUF_SAVED     0x04   /* MAP: the password - and the user, when none is
                                given - from the unlocked password list, for
                                the domain or, with none, the server */
#define NUF_DOWN      0x08   /* QUERY: the drive's connection is down; the
                                next use of the drive makes it again */

typedef struct {
    uint32_t drive;      /* 0 = A */
    uint32_t status;     /* out: 0, or a DOS error (ERR_*) */
    uint32_t flags;      /* out: NUF_* for QUERY */
    char     server[64];
    char     share[80];
    char     user[64];
    char     pass[64];
    char     domain[64];
    uint32_t step;       /* out, MAP failed: the MNT_* step */
    uint32_t srvstatus;  /* out, MAP failed: the server's status, or 0 */
} netuse_req;

/* THE PASSWORD LIST (NET LOGON).  A user's saved passwords and remembered
   connections are a file, NAME.PWL beside NET.EXE, encrypted with a key made
   from the list's own password.  NET.EXE reads and writes the file and asks
   for the passwords; SMBFS.SYS does everything else.  Once unlocked, the
   list and its key stay in SMBFS's memory until NET LOGOFF (PWL_LOCK) or a
   restart, and a NUF_SAVED map takes its password from there.  No PWL_*
   call ever hands a saved password, or the key, back to a program: every
   change comes back as the whole file, encrypted (data/len), for NET.EXE to
   write.  DRV\SMBFS\PWL.C has the file format. */
#define PWL_FILE_MAX   12288   /* the largest file: header, entries, tag */
#define PWL_CREDS      24      /* saved passwords in one list */
#define PWL_MAPS       26      /* remembered connections, one a letter */

#define PWL_STATUS     1       /* out: flags 1 if a list is unlocked, owner,
                                  index = passwords saved, drive = connections */
#define PWL_CREATE     2       /* in: owner, pass, seed.  A new empty list,
                                  unlocked; out: the file */
#define PWL_UNLOCK     3       /* in: owner, pass, the file.  Unlock it */
#define PWL_LOCK       4       /* forget the unlocked list (NET LOGOFF) */
#define PWL_ADDCRED    5       /* in: target, user, secret, seed; out: the file */
#define PWL_DELCRED    6       /* in: target (user, if given); out: the file */
#define PWL_ADDMAP     7       /* in: drive, flags, server, share, user, domain,
                                  seed; out: the file */
#define PWL_DELMAP     8       /* in: drive, seed; out: the file */
#define PWL_GETCRED    9       /* in: index; out: target, user - never secret */
#define PWL_GETMAP     10      /* in: index; out: drive, flags, server, share,
                                  user, domain */
#define PWL_CHANGE     11      /* in: owner, pass (the old), newpass, the file,
                                  seed.  Unlocked with the new; out: the file */

#define PWLE_OK        0
#define PWLE_LOCKED    1       /* no list is unlocked */
#define PWLE_BADPASS   2       /* the password does not open the file - or the
                                  file was changed, which GCM cannot tell apart */
#define PWLE_BADFILE   3       /* not a password list this version can read */
#define PWLE_FULL      4       /* no room for another entry */
#define PWLE_NOMORE    5       /* GETCRED/GETMAP: past the last one */
#define PWLE_NOTFOUND  6       /* DELCRED/DELMAP: nothing matched */
#define PWLE_MEMORY    7       /* the driver had no memory for the list */
#define PWLE_OWNER     8       /* the file is another user's list */
#define PWLE_ARGS      9       /* a field the call needs is empty or too long */

typedef struct {
    uint32_t op;           /* PWL_* */
    uint32_t status;       /* out: PWLE_* */
    uint32_t index;        /* in: GETCRED/GETMAP; out STATUS: passwords saved */
    uint32_t drive;        /* ADDMAP/DELMAP/GETMAP: the letter, 0 = A;
                              out STATUS: connections remembered */
    uint32_t flags;        /* ADDMAP/GETMAP: NUF_SMB1; out STATUS: 1 unlocked */
    uint32_t len;          /* in: bytes of the file in data; out: of the new one */
    uint32_t spare[2];
    uint8_t  seed[64];     /* in: noise for the driver's random numbers - when
                              the keys were pressed, read off a running count */
    char     owner[32];    /* the list's user name */
    char     pass[64];     /* the list's password (CREATE, UNLOCK; CHANGE's old) */
    char     newpass[64];  /* CHANGE: the new password */
    char     target[64];   /* a saved password's domain - or server, when the
                              connection names no domain */
    char     user[64];
    char     secret[64];   /* ADDCRED: the password to save.  Never filled in */
    char     server[64];   /* a remembered connection */
    char     share[80];
    char     domain[64];
    uint8_t  data[PWL_FILE_MAX]; /* the file, in and out */
} pwl_req;

#endif /* REDIR_H */
