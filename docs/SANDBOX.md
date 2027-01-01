# Page sandbox

On Linux, `--page-sandbox` takes away from page processes what they don't need. It's off unless you ask for it, and it's **weaker than Chromium's sandbox**. Nobody has audited it.

It protects against a page that takes over its process through a bug, for example in a video decoder. Such a page can't:

- read your files, or write any outside the cache of its own browser context
- read the environment of the browser, such as tokens of a build server
- start programs, or reach other processes through signals, memory or local sockets (Docker, D-Bus, the desktop)

**It still can:**

- use the network, including `localhost`, private addresses and the metadata services of cloud providers
- read all cookies and storage of its context. With a profile, that's every login in it. Sites aren't separated from each other
- change cookies of any site in its context, because the front process believes what a page process says about them
- see which files exist and how large they are, but not what's in them
- use bugs of the kernel, measure what other programs do to the processor, and keep it busy

## What it needs

Landlock (Linux 5.13 or later) and seccomp. Neither needs root or user namespaces, so it works in Docker and on build servers. Without them the browser prints why and doesn't start: it never runs quietly without the sandbox. `blood-browser doctor` tells you whether it works on a computer.

It doesn't work with WebDriver servers yet, nor with windows (`--headed`): a process with a connection to an X server can read every key and type into any window. macOS and Windows have no page sandbox so far.

## How it works

A page process applies the rules in [`pkg/app/c/sandbox.c`](../pkg/app/c/sandbox.c) to itself before its first thread. From then on neither it nor anything it starts can lift them.

- **Files:** it may read fonts, certificates, time zones, libraries and how names are looked up. The list is in [`page_sandbox.blood`](../pkg/app/page_sandbox.blood). Fontconfig's files can add folders, but never one that contains the home folder.
- **Its context's files:** it may read the sites of a kept profile, not its `Cookies` file, and write its own HTTP cache.
- **Uploads and `file:` pages:** the front process opens them and hands them over. It does so only for what a client has named with `DOM.setFileInputFiles`, `input.setFiles` or by opening a `file:` address, never for what a page asks. The path of a link counts as the place it leads to, and links inside a chosen folder are left out. A page opened from a file may read others, and so may what it embeds, until it goes to a site.
- **System calls:** those in the list, and all others fail with `EPERM`. The process doesn't die, so a new version of the C library shows as an error.

**One process, one context.** The folders of a context stay open to a process until it ends, so with the sandbox a process never serves another context. Popups that their opener can reach share its process. Another page of the context gets a process of its own with the same folders, or that of a page that was closed, as without the sandbox: a page that had taken over its process could then see the next page of its own context. A kept profile's processes end with their pages, and with `--process-per-page` all do. When a context is closed, so are its processes.

**One process waits for the next page**, so that a page needn't wait for a process: from the start, and again after each new context from the second on. It has all its rules before it reads or opens anything, knows no context, and may write one folder, which is empty. When a context gets it, that folder becomes the context's: rules are for the folder itself, so the front process only gives it another name. A context that has another page open, or a kept profile, gets a process that starts then.

`packaging/flashwright/ci/sandbox.mjs` tries about 50 ways out in the real program, on every Linux build. Each has to work without the sandbox and fail with it.
