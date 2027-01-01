#!/bin/bash
# The checks of the process with the windows (pkg/window), on a virtual display of its own. Needs gcc, Xvfb and libXtst.
set -e
cd "$(dirname "$0")/../.."
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
gcc -std=gnu11 -O2 -Wall -D_GNU_SOURCE ${SANITIZE:+-g -fsanitize=address,undefined} -o "$work/door" tests/window/door.c pkg/window/c/desk.c pkg/window/c/x11.c pkg/app/c/sandbox.c -lpthread
printf '#!/bin/sh\necho /etc/hostname\n' >"$work/zenity"; chmod +x "$work/zenity" # a person who chooses that file
PATH="$work:$PATH" timeout 60 xvfb-run -a -s "-screen 0 1400x900x24 -noreset" "$work/door"
