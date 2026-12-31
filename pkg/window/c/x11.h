// The part of Xlib's interface that the window uses. Its libraries are opened when a window is asked for, so that neither
// building nor running without a window needs them. The layouts are those of X11's headers, which haven't changed since 1987.
#pragma once
#include <stdint.h>

typedef unsigned long XID, Atom, Time;
typedef struct Display Display;
typedef struct Visual { void *ext; XID id; int class; unsigned long red, green, blue; int bits, entries; } Visual;
typedef struct GCStruct *GC;

typedef struct { int type; unsigned long serial; int send; Display *display; XID window; } XAny;
typedef struct { XAny a; XID root, sub; Time time; int x, y, x_root, y_root; unsigned state, detail; int same; } XInput; // keys, buttons, pointer moves
typedef struct { XAny a; XID root, sub; Time time; int x, y, x_root, y_root, mode, detail, same, focus; unsigned state; } XCrossing;
typedef struct { XAny a; int x, y, w, h, count; } XExpose;
typedef struct { XAny a; int state; } XVisibility;
typedef struct { XAny event; XID window; int x, y, w, h, border; XID above; int override; } XConfigure;
typedef struct { XAny a; XID type; int format; union { char b[20]; long l[5]; } data; } XClient;
typedef struct { XAny a; Atom atom; Time time; int state; } XProperty;
typedef struct { XAny a; Atom selection; Time time; } XSelClear;
typedef struct { XAny a; XID requestor; Atom selection, target, property; Time time; } XSelRequest; // `a.window` owns it
typedef struct { XAny a; Atom selection, target, property; Time time; } XSelection;              // `a.window` asked
typedef struct { XAny a; int mode, detail; } XFocus;
typedef struct { XAny a; int request, first, count; } XMapping;
typedef union { int type; XAny any; XInput in; XCrossing cross; XExpose expose; XVisibility sight; XConfigure conf; XClient client;
    XProperty prop; XSelClear clear; XSelRequest ask; XSelection sel; XFocus focus; XMapping map; long pad[24]; } XEvent;

typedef struct XImage { int width, height, xoffset, format; char *data; int byte_order, unit, bit_order, pad, depth, bytes_per_line, bits_per_pixel;
    unsigned long red, green, blue; char *obdata; void *f[6]; } XImage;
typedef struct { XID seg; int shmid; char *addr; int read_only; } XShm;
typedef struct { long flags; int x, y, w, h, min_w, min_h, max_w, max_h, inc_w, inc_h, a[4], base_w, base_h, gravity; } XSizeHints;
typedef struct { char *name, *class; } XClassHint;
typedef struct { Display *display; int error; unsigned long resource, serial; unsigned char code, request, minor; } XError;
typedef struct { unsigned long pixel; unsigned short red, green, blue; char flags, pad; } XColor;
typedef struct { void *im; } *XIC;
typedef struct XIMStruct *XIM;

enum { KeyPress = 2, KeyRelease, ButtonPress, ButtonRelease, MotionNotify, EnterNotify, LeaveNotify, FocusIn, FocusOut, Expose = 12,
    VisibilityNotify = 15, UnmapNotify = 18, MapNotify = 19, ConfigureNotify = 22, PropertyNotify = 28, SelectionClear, SelectionRequest, SelectionNotify,
    ClientMessage = 33, MappingNotify };

#define X_FUNCTIONS(F) \
    F(Display *, XOpenDisplay, (const char *)) \
    F(int, XCloseDisplay, (Display *)) \
    F(int, XConnectionNumber, (Display *)) \
    F(char *, XResourceManagerString, (Display *)) \
    F(int, XPending, (Display *)) \
    F(int, XNextEvent, (Display *, XEvent *)) \
    F(int, XPeekEvent, (Display *, XEvent *)) \
    F(int, XFilterEvent, (XEvent *, XID)) \
    F(int, XFlush, (Display *)) \
    F(int, XSync, (Display *, int)) \
    F(int, XDefaultScreen, (Display *)) \
    F(XID, XRootWindow, (Display *, int)) \
    F(Visual *, XDefaultVisual, (Display *, int)) \
    F(int, XDefaultDepth, (Display *, int)) \
    F(int, XDisplayWidth, (Display *, int)) \
    F(int, XDisplayHeight, (Display *, int)) \
    F(XID, XCreateSimpleWindow, (Display *, XID, int, int, unsigned, unsigned, unsigned, unsigned long, unsigned long)) \
    F(int, XSetWindowBackground, (Display *, XID, unsigned long)) \
    F(int, XClearArea, (Display *, XID, int, int, unsigned, unsigned, int)) \
    F(int, XDestroyWindow, (Display *, XID)) \
    F(int, XSelectInput, (Display *, XID, long)) \
    F(int, XMapRaised, (Display *, XID)) \
    F(int, XUnmapWindow, (Display *, XID)) \
    F(int, XIconifyWindow, (Display *, XID, int)) \
    F(int, XMoveWindow, (Display *, XID, int, int)) \
    F(int, XResizeWindow, (Display *, XID, unsigned, unsigned)) \
    F(int, XMoveResizeWindow, (Display *, XID, int, int, unsigned, unsigned)) \
    F(int, XTranslateCoordinates, (Display *, XID, XID, int, int, int *, int *, XID *)) \
    F(int, XSetInputFocus, (Display *, XID, int, Time)) \
    F(void, XSetWMNormalHints, (Display *, XID, XSizeHints *)) \
    F(int, XSetClassHint, (Display *, XID, XClassHint *)) \
    F(int, XSetWMProtocols, (Display *, XID, Atom *, int)) \
    F(int, XStoreName, (Display *, XID, const char *)) \
    F(Atom, XInternAtom, (Display *, const char *, int)) \
    F(int, XChangeProperty, (Display *, XID, Atom, Atom, int, int, const unsigned char *, int)) \
    F(int, XDeleteProperty, (Display *, XID, Atom)) \
    F(int, XGetWindowProperty, (Display *, XID, Atom, long, long, int, Atom, Atom *, int *, unsigned long *, unsigned long *, unsigned char **)) \
    F(int, XFree, (void *)) \
    F(int, XSendEvent, (Display *, XID, int, long, XEvent *)) \
    F(GC, XCreateGC, (Display *, XID, unsigned long, void *)) \
    F(XImage *, XCreateImage, (Display *, Visual *, unsigned, int, int, char *, unsigned, unsigned, int, int)) \
    F(int, XPutImage, (Display *, XID, GC, XImage *, int, int, int, int, unsigned, unsigned)) \
    F(XID, XCreateFontCursor, (Display *, unsigned)) \
    F(XID, XCreateBitmapFromData, (Display *, XID, const char *, unsigned, unsigned)) \
    F(XID, XCreatePixmapCursor, (Display *, XID, XID, XColor *, XColor *, unsigned, unsigned)) \
    F(int, XDefineCursor, (Display *, XID, XID)) \
    F(int, XSetSelectionOwner, (Display *, Atom, XID, Time)) \
    F(XID, XGetSelectionOwner, (Display *, Atom)) \
    F(int, XConvertSelection, (Display *, Atom, Atom, Atom, XID, Time)) \
    F(long, XExtendedMaxRequestSize, (Display *)) \
    F(long, XMaxRequestSize, (Display *)) \
    F(int, XRefreshKeyboardMapping, (XMapping *)) \
    F(int, XLookupString, (XInput *, char *, int, XID *, void *)) \
    F(int, XkbSetDetectableAutoRepeat, (Display *, int, int *)) \
    F(char *, XSetLocaleModifiers, (const char *)) \
    F(XIM, XOpenIM, (Display *, void *, char *, char *)) \
    F(XIC, XCreateIC, (XIM, ...)) \
    F(void, XDestroyIC, (XIC)) \
    F(int, XCloseIM, (XIM)) \
    F(void, XSetICFocus, (XIC)) \
    F(int, Xutf8LookupString, (XIC, XInput *, char *, int, XID *, int *)) \
    F(void *, XSetErrorHandler, (int (*)(Display *, XError *))) \
    F(void *, XSetIOErrorHandler, (int (*)(Display *)))
#define SHM_FUNCTIONS(F) \
    F(int, XShmQueryExtension, (Display *)) \
    F(int, XShmGetEventBase, (Display *)) \
    F(XImage *, XShmCreateImage, (Display *, Visual *, unsigned, int, char *, XShm *, unsigned, unsigned)) \
    F(int, XShmAttach, (Display *, XShm *)) \
    F(int, XShmDetach, (Display *, XShm *)) \
    F(int, XShmPutImage, (Display *, XID, GC, XImage *, int, int, int, int, unsigned, unsigned, int))
