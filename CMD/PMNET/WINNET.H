/*
 * WINNET.H - the numbers of the Windows 3.1 network driver interface that
 * PMNET.DRV uses: what WNetGetCaps is asked and answers, and the status
 * codes.  The interface is Microsoft's (the Windows 3.1 DDK describes
 * it); this file holds only what the driver needs, each name defined only
 * when Open Watcom's own headers have not.
 */
#ifndef PMNET_WINNET_H
#define PMNET_WINNET_H

/* WNetGetCaps: what is asked */
#ifndef WNNC_SPEC_VERSION
#define WNNC_SPEC_VERSION       0x0001
#endif
#ifndef WNNC_NET_TYPE
#define WNNC_NET_TYPE           0x0002
#endif
#ifndef WNNC_DRIVER_VERSION
#define WNNC_DRIVER_VERSION     0x0003
#endif
#ifndef WNNC_CONNECTION
#define WNNC_CONNECTION         0x0006
#endif

/* ...and the bits of the answer this driver gives */
#ifndef WNNC_CON_CancelConnection
#define WNNC_CON_CancelConnection 0x0002
#endif
#ifndef WNNC_CON_GetConnections
#define WNNC_CON_GetConnections 0x0004
#endif

/* WNetGetDirectoryType */
#ifndef WNDT_NORMAL
#define WNDT_NORMAL             0
#endif

/* status codes */
#ifndef WN_SUCCESS
#define WN_SUCCESS              0x0000
#endif
#ifndef WN_NOT_SUPPORTED
#define WN_NOT_SUPPORTED        0x0001
#endif
#ifndef WN_MORE_DATA
#define WN_MORE_DATA            0x0003
#endif
#ifndef WN_BAD_POINTER
#define WN_BAD_POINTER          0x0004
#endif
#ifndef WN_ACCESS_DENIED
#define WN_ACCESS_DENIED        0x0007
#endif
#ifndef WN_NOT_CONNECTED
#define WN_NOT_CONNECTED        0x0030
#endif
#ifndef WN_NO_ERROR
#define WN_NO_ERROR             0x0050
#endif

#endif /* PMNET_WINNET_H */
