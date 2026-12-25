#ifndef LUKAUTE_WIN32_GUI_H
#define LUKAUTE_WIN32_GUI_H

#include <stdint.h>
#include <stdbool.h>

/* Built-in user32.dll API identifiers. */
#define WIN32_SC_REGISTERCLASSA   0x7020U
#define WIN32_SC_REGISTERCLASSW   0x7021U
#define WIN32_SC_CREATEWINDOWEXA  0x7022U
#define WIN32_SC_CREATEWINDOWEXW  0x7023U
#define WIN32_SC_SHOWWINDOW       0x7024U
#define WIN32_SC_UPDATEWINDOW     0x7025U
#define WIN32_SC_GETDC            0x7026U
#define WIN32_SC_RELEASEDC        0x7027U
#define WIN32_SC_INVALIDATERECT   0x7028U
#define WIN32_SC_GETCLIENTRECT    0x7029U
#define WIN32_SC_GETWINDOWRECT    0x702AU
#define WIN32_SC_DESTROYWINDOW    0x702BU
#define WIN32_SC_SETWINDOWTEXTA   0x702CU
#define WIN32_SC_SETWINDOWTEXTW   0x702DU
#define WIN32_SC_DEFWINDOWPROCA   0x702EU
#define WIN32_SC_DEFWINDOWPROCW   0x702FU
#define WIN32_SC_MESSAGEBOXA      0x7030U
#define WIN32_SC_MESSAGEBOXW      0x7031U
#define WIN32_SC_BEGINPAINT       0x7032U
#define WIN32_SC_ENDPAINT         0x7033U
#define WIN32_SC_GETSYSTEMMETRICS 0x7034U
#define WIN32_SC_FILLRECT         0x7035U

/* Built-in gdi32.dll API identifiers. */
#define WIN32_SC_TEXTOUTA         0x7040U
#define WIN32_SC_TEXTOUTW         0x7041U
#define WIN32_SC_RECTANGLE        0x7042U
#define WIN32_SC_MOVETOEX         0x7043U
#define WIN32_SC_LINETO           0x7044U
#define WIN32_SC_SETTEXTCOLOR     0x7045U
#define WIN32_SC_SETBKCOLOR       0x7046U
#define WIN32_SC_SETBKMODE        0x7047U
#define WIN32_SC_CREATESOLIDBRUSH 0x7048U
#define WIN32_SC_DELETEOBJECT     0x7049U
#define WIN32_SC_SELECTOBJECT     0x704AU
#define WIN32_SC_CREATEPEN        0x704BU

#define WIN32_GUI_MAX_ARGS 12U

void win32_gui_reset(void);
unsigned win32_gui_api_argument_count(uint32_t api_id);
int64_t win32_gui_dispatch(uint32_t api_id,
                           const uint64_t args[WIN32_GUI_MAX_ARGS],
                           bool is_32bit,
                           uint64_t process_cr3);

#endif
