# Windows on the desktop

`--headed` shows each page in a window of its own, `--toolbar` adds an address field and buttons to it. This works on Linux with X11, and on Wayland desktops through XWayland. On other systems a launch that asks for windows ends with an error that says so.

## Differences from headed Chromium

- **Scrollbars take no room.** They lie over the page and are drawn only in the window. A page has the same layout with and without a window, and screenshots don't show them. That stays so when a client leaves out `--hide-scrollbars`, which Playwright passes only to headless browsers.
- **One page, one window.** There are no tabs.
- **A test's page keeps its size.** If the desktop gives a window another size than it asked for, as tiling desktops do, a page with a set viewport stays as it is. Without one (`viewport: null`) it follows its window.
- **A test's clicks don't reach the desktop.** Only what a person does in a window can put something on the desktop's clipboard or open a file dialog. Otherwise a run would overwrite what you've just copied.
- **File and color dialogs** are zenity's or kdialog's. Without either, the window says what to install.

On high-resolution screens the window follows `Xft.dpi` and `GDK_SCALE`. A test's page keeps the `deviceScaleFactor` that the test asked for; only its picture is enlarged.

## The process with the windows

Any X11 client can read all keys and screens, and type into other programs. So page processes never talk to the desktop. The first process starts one more, only with `--headed`, and that one has all windows (`pkg/window/c/x11.c`).

- Each page process inherits a socket, the door. It sends one end of a socket pair through it and keeps the other (`pkg/window/c/desk.c`). Window numbers belong to that connection, so a page can't name another page's window.
- Pictures are in shared memory that the page process creates and seals against shrinking. It writes what differs and names the rectangle. The window process maps the memory read-only and copies the rectangle to the X server.
- The window process checks everything a page sends: lengths, sizes, places, seals, cursor names, file patterns. A message that breaks the rules is ignored or ends that connection, and the other pages go on.
- A page gets the clipboard once for each time a person presses Ctrl+V in its window, never because it asks.
- If the window process ends, or the desktop does, every window counts as closed.

With [`--page-sandbox`](SANDBOX.md) a page process gets one connection before the sandbox closes, and the door is gone. Without it, a page that takes over its process can read your files and reach the desktop on its own, like any other program.

`tests/window/run.sh` checks all this on a virtual display, with a page that breaks each rule.
