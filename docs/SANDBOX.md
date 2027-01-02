# Page sandbox

On Linux, `--page-sandbox` takes away from page processes what they don't need. It's off unless you ask for it, and it's **weaker than Chromium's sandbox**. Nobody has audited it.

It protects against a page that takes over its process through a bug, for example in a video decoder. Such a page can't:

- read your files, or write any outside the cache of its own browser context
- read the environment of the browser, such as tokens of a build server
- start programs, or reach other processes through signals, memory or local sockets (Docker, D-Bus, the desktop)

**It still can:**

- use the network, including `localhost`, private addresses and the metadata services of cloud providers. An X server that listens on TCP and asks nobody for a password (`xhost +`) is among that, and so is this browser's own debugging port if it has one: whoever reaches that without a `--token` can open `file:` pages. Use `--remote-debugging-pipe`
- read all cookies and storage of its context. With a profile, that's every login in it. Sites aren't separated from each other
- change cookies of any site in its context, because the front process believes what a page process says about them
- see which files exist and how large they are, but not what's in them
- use bugs of the kernel, measure what other programs do to the processor, and keep it busy

## What it needs

Landlock (Linux 5.13 or later) and seccomp. Neither needs root or user namespaces, so it works in Docker and on build servers. Without them the browser prints why and doesn't start: it never runs quietly without the sandbox. `blood-browser doctor` tells you whether it works on a computer.

It works with windows (`--headed`). It doesn't work with WebDriver servers yet, and macOS and Windows have no page sandbox so far.

## How it works

A page process applies the rules in [`pkg/app/c/sandbox.c`](../pkg/app/c/sandbox.c) to itself before its first thread. From then on neither it nor anything it starts can lift them.

- **Files:** it may read fonts, certificates, time zones, libraries and how names are looked up. The list is in [`page_sandbox.blood`](../pkg/app/page_sandbox.blood). Fontconfig's files can add folders, but never one that contains the home folder.
- **Its context's files:** it may read the sites of a kept profile, not its `Cookies` file, and write its own HTTP cache.
- **Uploads and `file:` pages:** the front process opens them and hands them over. It does so only for what a client has named with `DOM.setFileInputFiles`, `input.setFiles` or by opening a `file:` address, never for what a page asks. The path of a link counts as the place it leads to, and links inside a chosen folder are left out. A page opened from a file may read others and list folders, and so may what it embeds, until it goes to a site. Chosen files aren't copied: the process asks again each time it reads one.
- **Large blobs:** from 16 MB on they go to disk. The front process makes the file and hands it over, open and without a name: nobody else can open it, and the system frees it as soon as no process has it, also after a crash. It's on a real disk with 2 GB free, in `TMPDIR`, `/var/tmp`, `~/.cache` or `/tmp`, whichever is first. `/tmp` is often memory, and then it's left out. Without such a place blobs stay in memory. So that a page process that somebody took over can't fill the disk, it gets at most 32 such files, no file it writes gets longer than 1.5 GB (`RLIMIT_FSIZE`), and each further file needs 1.5 GB more of free space. An honest page never notices: files that no blob needs any more are emptied and used again, and when there's no further file, blobs share one.
- **Windows:** whoever has a connection to an X server can read every key and type into any window, so only [a process of its own](HEADED.md#the-process-with-the-windows) has one. A page process normally inherits a way to open any number of connections to that process. In the sandbox it makes its one connection first and gives up the way to others. It can then open windows, change what its own windows show, and ask for what a person's click or key allows (a file dialog, the clipboard), but it can't see or touch another page's. Besides the calls that every page process has, it may only create memory for pictures (`memfd_create` with those two flags and no others).
- **Files a person chooses in a window:** the process with the windows tells the front process which, and for which page, as the kernel names it. An address typed into the toolbar isn't a client's word, so `file:` addresses don't open there.
- **System calls:** those in the list, and all others fail with `EPERM`. The process doesn't die, so a new version of the C library shows as an error.

**One process, one context.** The folders of a context stay open to a process until it ends, so with the sandbox a process never serves another context. Popups that their opener can reach share its process. Another page of the context gets a process of its own with the same folders, or that of a page that was closed, as without the sandbox: a page that had taken over its process could then see the next page of its own context. A kept profile's processes end with their pages, and with `--headed` or `--process-per-page` all do. When a context is closed, so are its processes.

**One process waits for the next page**, so that a page needn't wait for a process: from the start, and again after each new context from the second on. It has all its rules before it reads or opens anything, knows no context, and may write one folder, which is empty. When a context gets it, that folder becomes the context's: rules are for the folder itself, so the front process only gives it another name. A context that has another page open, or a kept profile, gets a process that starts then.

`packaging/flashwright/ci/sandbox.mjs` tries about 50 ways out in the real program, on every Linux build, and with `--headed` some more: to reach the X server, to read another page's picture, and to open more windows than its own. Each has to work without the sandbox and fail with it.
