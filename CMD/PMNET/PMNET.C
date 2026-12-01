/*
 * PMNET.C - PMNET.DRV, the Windows network driver for PM-DOS's NET USE
 * drives (0.72).
 *
 * A letter NET USE connected before Windows started is there under
 * Windows - RMDOS serves it through PMDOS.386 or, in standard mode, the
 * real-mode bridge - and File Manager reads and writes it.  But Windows
 * did not know it for a network connection: it had the plain drive icon
 * and no share name in File Manager's title.  Windows asks its network
 * driver which share a letter is (WNetGetConnection); this driver answers
 * for PM-DOS's letters.
 *
 *   Windows 3.1, or Windows for Workgroups with no network of its own:
 *       [boot] network.drv=pmnet.drv
 *   Windows for Workgroups with its network: the second network,
 *       [boot] secondnet.drv=pmnet.drv and [Network] multinet=pmnet
 *       (WFWNET.DRV asks it about every letter WFWNET.DRV does not know)
 *
 * The answer comes from RMDOS, INT 2Fh AX=F150h (RMNET3.INC, n2_uncapi),
 * which asks the parked kernel's SMBFS.  Windows for Workgroups' own
 * redirector answers DOS's list of redirections (5F02h) itself and never
 * passes it on, so the driver asks RMDOS directly: a real-mode interrupt
 * through DPMI (0300h), with a block of conventional memory for the
 * answer and the stack.  NET USE cannot change a letter while Windows
 * runs, so each answer is kept.
 *
 * Connections cannot be made or ended from Windows: that is NET USE's,
 * before Windows starts.  Every other function of the interface answers
 * "not supported", with the parameters the interface gives it - Windows
 * calls these Pascal style, and the callee clears the stack.
 *
 * Built with Open Watcom 1.9 as a 16-bit Windows DLL, large model.
 */
#include <windows.h>
#include <string.h>
#include <i86.h>
#include "winnet.h"

#define DRIVER_VERSION  0x0100
#define PMNET_NET_TYPE  0x2B00          /* a network type of its own */

#define PMN_API         0xF150          /* RMDOS's question (RMINFO.INC) */
#define PMN_SIG         0x504D          /* 'PM' */
#define PMN_ANS         0x6D70          /* 'pm': RMDOS answered */
#define PMN_NAMELEN     150             /* "\\server\share", its end included */
#define PMN_BUSY        21              /* RMDOS's request was out: ask again */

#define DOSBLOCK        2048            /* the name at 0, a real-mode stack above */

/* DPMI 0300h's real-mode call structure */
#pragma pack( push, 1 )
typedef struct {
    DWORD edi, esi, ebp, reserved, ebx, edx, ecx, eax;
    WORD  flags, es, ds, fs, gs, ip, cs, sp, ss;
} RMCALL;
#pragma pack( pop )

#define LETTER_UNKNOWN  0
#define LETTER_NET      1               /* a NET USE letter: its name is kept */
#define LETTER_OTHER    2               /* not one of PM-DOS's */

static BYTE   g_state[26];
static char   g_names[26][PMN_NAMELEN];
static WORD   g_dossel;                 /* the conventional-memory block */
static WORD   g_dosseg;                 /* ...its real-mode segment */
static RMCALL g_call;

int FAR PASCAL LibMain( HINSTANCE inst, WORD dataseg, WORD heapsize, LPSTR cmdline )
{
    DWORD block;

    (void)inst; (void)dataseg; (void)heapsize; (void)cmdline;
    block = GlobalDosAlloc( DOSBLOCK );
    g_dossel = LOWORD( block );
    g_dosseg = HIWORD( block );
    return 1;
}

/* how = 0: the driver is being let go while Windows runs, and the block
   goes back; how = 1: Windows is ending, and takes everything back itself */
int FAR PASCAL WEP( int how )
{
    if ( how == 0 && g_dossel != 0 ) {
        GlobalDosFree( g_dossel );
        g_dossel = 0;
    }
    return 1;
}

/* "X:" -> 0..25, anything else -1 */
static int drive_of( LPSTR name )
{
    char letter;

    if ( name == NULL || name[0] == 0 || name[1] != ':' || name[2] != 0 ) return -1;
    letter = name[0];
    if ( letter >= 'a' && letter <= 'z' ) letter = (char)( letter - 'a' + 'A' );
    if ( letter < 'A' || letter > 'Z' ) return -1;
    return letter - 'A';
}

/* ask RMDOS which share the letter is: 0 with the name in g_names,
   PMN_BUSY, or something else for a letter that is not PM-DOS's (or no
   RMDOS at all: a DOS that does not know the call leaves BX alone) */
static WORD ask_rmdos( int drive )
{
    union REGS   regs;
    struct SREGS sregs;
    char FAR    *answer;
    RMCALL FAR  *call = &g_call;

    if ( g_dossel == 0 ) return 1;
    _fmemset( call, 0, sizeof( *call ) );
    call->eax = PMN_API;
    call->ebx = PMN_SIG;
    call->edx = (DWORD)drive;
    call->es  = g_dosseg;               /* ES:DI = the block, offset 0 */
    call->ss  = g_dosseg;
    call->sp  = DOSBLOCK - 2;
    segread( &sregs );
    regs.w.ax = 0x0300;                 /* simulate a real-mode interrupt */
    regs.w.bx = 0x002F;
    regs.w.cx = 0;                      /* nothing copied from this stack */
    sregs.es  = FP_SEG( call );
    regs.w.di = FP_OFF( call );
    int86x( 0x31, &regs, &regs, &sregs );
    if ( regs.w.cflag ) return 1;
    if ( (WORD)call->ebx != PMN_ANS ) return 1;
    if ( (WORD)call->eax != 0 ) return (WORD)call->eax;
    answer = (char FAR *)MAKELP( g_dossel, 0 );
    _fmemcpy( g_names[drive], answer, PMN_NAMELEN );
    g_names[drive][PMN_NAMELEN - 1] = 0;
    return 0;
}

/* ---- connections ----------------------------------------------------- */

/* which share a letter is: "\\server\share" */
UINT FAR PASCAL WNetGetConnection( LPSTR local, LPSTR remote, UINT FAR *size )
{
    int  drive = drive_of( local );
    WORD rc;
    UINT need;

    if ( drive < 0 ) return WN_NOT_CONNECTED;
    if ( remote == NULL || size == NULL ) return WN_BAD_POINTER;
    if ( g_state[drive] == LETTER_OTHER ) return WN_NOT_CONNECTED;
    if ( g_state[drive] == LETTER_UNKNOWN ) {
        rc = ask_rmdos( drive );
        if ( rc == PMN_BUSY ) return WN_NOT_CONNECTED;      /* asked again next time */
        g_state[drive] = (BYTE)( ( rc == 0 ) ? LETTER_NET : LETTER_OTHER );
        if ( rc != 0 ) return WN_NOT_CONNECTED;
    }
    need = (UINT)strlen( g_names[drive] ) + 1;
    if ( *size < need ) {
        *size = need;
        return WN_MORE_DATA;
    }
    _fmemcpy( remote, g_names[drive], need );
    *size = need;
    return WN_SUCCESS;
}

UINT FAR PASCAL WNetAddConnection( LPSTR netpath, LPSTR password, LPSTR local )
{
    (void)netpath; (void)password; (void)local;
    return WN_NOT_SUPPORTED;
}

/* A PM-DOS letter is NET USE's, made before Windows started, and ends
   the same way.  WFWNET.DRV lists it in its Disconnect Network Drive
   box all the same (it asks this driver about every letter), and says
   "Access denied" to this answer; without the CancelConnection
   capability behind it, it never asked and said "Out of memory". */
UINT FAR PASCAL WNetCancelConnection( LPSTR name, BOOL force )
{
    (void)name; (void)force;
    return WN_ACCESS_DENIED;
}

WORD FAR PASCAL WNetRestoreConnection( HWND owner, LPSTR device )
{
    (void)owner; (void)device;
    return WN_SUCCESS;                  /* nothing to make again */
}

/* ---- capabilities ---------------------------------------------------- */

/* the second network beside WFWNET.DRV ([boot] secondnet.drv=pmnet.drv),
   rather than Windows' only network driver: 1 or 0, looked up once */
static int g_second = -1;

static int is_second( void )
{
    char line[64];
    int  i;

    if ( g_second < 0 ) {
        GetPrivateProfileString( "boot", "secondnet.drv", "", line, sizeof( line ), "SYSTEM.INI" );
        for ( i = 0; line[i] != 0; i++ ) {
            if ( line[i] >= 'a' && line[i] <= 'z' ) line[i] = (char)( line[i] - 'a' + 'A' );
        }
        g_second = ( strstr( line, "PMNET" ) != NULL ) ? 1 : 0;
    }
    return g_second;
}

WORD FAR PASCAL WNetGetCaps( WORD index )
{
    WORD connection = WNNC_CON_GetConnections;

    switch ( index ) {
    case WNNC_SPEC_VERSION:   return 0x030A;
    case WNNC_NET_TYPE:       return PMNET_NET_TYPE;
    case WNNC_DRIVER_VERSION: return DRIVER_VERSION;
    case WNNC_CONNECTION:
        /* As the second network, WFWNET.DRV's Disconnect box lists the
           letters anyway, and asks this driver to end one only when it
           says it can (WNetCancelConnection: "Access denied").  As the
           only network driver, saying so would put a Disconnect item in
           File Manager that never works. */
        if ( is_second() ) connection |= WNNC_CON_CancelConnection;
        return connection;
    default:                  return 0;
    }
}

WORD FAR PASCAL WNetEnable( void )
{
    return WN_SUCCESS;
}

WORD FAR PASCAL WNetDisable( void )
{
    return WN_SUCCESS;
}

WORD FAR PASCAL WNetGetUser( LPSTR user, LPINT size )
{
    (void)user; (void)size;
    return WN_NOT_SUPPORTED;
}

/* ---- dialogs: none ---------------------------------------------------- */

WORD FAR PASCAL WNetConnectDialog( HWND owner, WORD type )
{
    (void)owner; (void)type;
    return WN_NOT_SUPPORTED;
}

WORD FAR PASCAL WNetDisconnectDialog( HWND owner, WORD type )
{
    (void)owner; (void)type;
    return WN_NOT_SUPPORTED;
}

WORD FAR PASCAL WNetConnectionDialog( HWND owner, WORD type )
{
    (void)owner; (void)type;
    return WN_NOT_SUPPORTED;
}

WORD FAR PASCAL WNetDeviceMode( HWND owner )
{
    (void)owner;
    return WN_NOT_SUPPORTED;
}

WORD FAR PASCAL WNetBrowseDialog( HWND owner, WORD type, LPSTR path )
{
    (void)owner; (void)type; (void)path;
    return WN_NOT_SUPPORTED;
}

WORD FAR PASCAL WNetViewQueueDialog( HWND owner, LPSTR queue )
{
    (void)owner; (void)queue;
    return WN_NOT_SUPPORTED;
}

WORD FAR PASCAL WNetPropertyDialog( HWND owner, WORD button, WORD sel, LPSTR name, WORD type )
{
    (void)owner; (void)button; (void)sel; (void)name; (void)type;
    return WN_NOT_SUPPORTED;
}

WORD FAR PASCAL WNetGetPropertyText( WORD button, WORD sel, LPSTR name, LPSTR text, WORD size, WORD type )
{
    (void)button; (void)sel; (void)name; (void)text; (void)size; (void)type;
    return WN_NOT_SUPPORTED;
}

/* ---- directories, errors --------------------------------------------- */

WORD FAR PASCAL WNetGetDirectoryType( LPSTR path, LPINT type )
{
    (void)path;
    if ( type != NULL ) *type = WNDT_NORMAL;
    return WN_SUCCESS;
}

WORD FAR PASCAL WNetDirectoryNotify( HWND owner, LPSTR path, WORD what )
{
    (void)owner; (void)path; (void)what;
    return WN_SUCCESS;
}

WORD FAR PASCAL WNetGetError( LPINT error )
{
    if ( error != NULL ) *error = 0;
    return WN_NO_ERROR;
}

WORD FAR PASCAL WNetGetErrorText( WORD error, LPSTR text, LPINT size )
{
    (void)error; (void)text; (void)size;
    return WN_NOT_SUPPORTED;
}

/* ---- printing: none --------------------------------------------------- */

WORD FAR PASCAL WNetOpenJob( LPSTR queue, LPSTR title, WORD copies, LPINT file )
{
    (void)queue; (void)title; (void)copies; (void)file;
    return WN_NOT_SUPPORTED;
}

WORD FAR PASCAL WNetCloseJob( WORD file, LPINT job, LPSTR queue )
{
    (void)file; (void)job; (void)queue;
    return WN_NOT_SUPPORTED;
}

WORD FAR PASCAL WNetWriteJob( HANDLE job, LPSTR data, LPINT size )
{
    (void)job; (void)data; (void)size;
    return WN_NOT_SUPPORTED;
}

WORD FAR PASCAL WNetAbortJob( LPSTR queue, WORD file )
{
    (void)queue; (void)file;
    return WN_NOT_SUPPORTED;
}

WORD FAR PASCAL WNetHoldJob( LPSTR queue, WORD job )
{
    (void)queue; (void)job;
    return WN_NOT_SUPPORTED;
}

WORD FAR PASCAL WNetReleaseJob( LPSTR queue, WORD job )
{
    (void)queue; (void)job;
    return WN_NOT_SUPPORTED;
}

WORD FAR PASCAL WNetCancelJob( LPSTR queue, WORD job )
{
    (void)queue; (void)job;
    return WN_NOT_SUPPORTED;
}

WORD FAR PASCAL WNetSetJobCopies( LPSTR queue, WORD job, WORD copies )
{
    (void)queue; (void)job; (void)copies;
    return WN_NOT_SUPPORTED;
}

WORD FAR PASCAL WNetWatchQueue( HWND owner, LPSTR local, LPSTR user, WORD tag )
{
    (void)owner; (void)local; (void)user; (void)tag;
    return WN_NOT_SUPPORTED;
}

WORD FAR PASCAL WNetUnwatchQueue( LPSTR local )
{
    (void)local;
    return WN_NOT_SUPPORTED;
}

WORD FAR PASCAL WNetLockQueueData( LPSTR queue, LPSTR user, LPVOID far *data )
{
    (void)queue; (void)user; (void)data;
    return WN_NOT_SUPPORTED;
}

WORD FAR PASCAL WNetUnlockQueueData( LPSTR queue )
{
    (void)queue;
    return WN_NOT_SUPPORTED;
}
