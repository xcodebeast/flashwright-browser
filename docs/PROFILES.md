# Profiles

With `--user-data-dir=DIR` the default browser context is kept in `DIR/Flashwright`, and the next browser with that folder has what sites stored. A WebDriver session with `--user-data-dir` in its Chrome options keeps its context the same way. Contexts that a client creates are never kept, nor is anything with `--incognito`, without `--user-data-dir`, for a server that gives each client a browser of its own, or for one with a token.

## What stays

| Kept | Gone with the browser |
| --- | --- |
| Cookies with an expiry | Cookies without one, `sessionStorage` |
| `localStorage`, IndexedDB, Cache Storage, private files (`navigator.storage`) | Permissions that a client granted |
| Service workers, their scripts and those they import | What pages had open |
| The HTTP cache, for up to two weeks | |

That is what Chromium's headless shell keeps. On the first navigation that a kept worker controls, the browser asks once more for its script and then for those it imported, as Chromium does, and installs the worker anew if one of them has changed. The HTTP cache may answer for imported scripts until the worker is a day old.

A killed browser loses at most a second of cookies. Everything else is on disk before a page or client hears that it's stored. Nothing waits for the disk itself, so a power cut can take more.

Per site and kind, about 260 MB can be kept. Larger changes work until the browser ends, and it says so once on standard error.

## Files

| File | Content |
| --- | --- |
| `Cookies` | Cookies, a key for each |
| `Sites/ORIGIN.worker` | The service workers of an origin. Characters other than `a-z`, `0-9`, `.` and `-` are written as `%xx`; very long origins are hashed |
| `Sites/ORIGIN.cache`, `.file`, `.db` | Its caches, private files and databases |
| `Sites/ORIGIN.local` | Its `localStorage` |
| `HTTP Cache/TIME/` | The HTTP cache (`cache_shared.blood`). A new one begins after two weeks or 4000 addresses. Cookies matter only to answers with `Vary: Cookie`, so what a session cached counts after it |
| `Lock` | Held while a file is written |
| `Handover` | Not from this browser: Flashwright has begun to give the folder's cookies and `localStorage` to Chromium, and hasn't finished |

All but the HTTP cache are journals. A change is added at the end, in one write:

```
u32 length of what follows the checksum    u32 its CRC-32C    u64 number
for each key: u32 length of the key, u32 length of its text, the key, the text
```

Texts that a page needs only when it uses them are stored behind all keys of their change, so opening a file reads the keys and passes over the rest. These are the rows of databases, and what cached answers and files hold: their text has a head, which is its first line, and a body. A change with bodies begins with `u32 0xffffffff` and the length of all its bodies, and a key with a body has the highest bit of its length set and the length of the body between the length of the head and the key.

All numbers are little-endian. An empty text takes a key away, and everything below it (`KEY\n...`). The number is higher than that of every change before, whoever wrote it. A browser that is killed while it writes leaves an incomplete change at the end, which readers ignore and the next writer cuts off. Pages check only the last change against its checksum; the front process checks all of a file when it has to read it. Once a file is more than 4 MB over twice what still counts, it's written anew and put in the old one's place.

The front process writes, before it tells other pages. Pages open a site's files themselves, each the first time they need it, and from then on take the changes that come with higher numbers. Service workers are different: the front process reads all `.worker` files when the context gets its first page, since pages have to know of a worker before they ask for anything, and keeps their scripts for the processes they run in. A page keeps a file open and reads bodies from it when a script asks for them, also after a tidied one has taken its place. So a page costs nothing for what it doesn't use, and the front process holds no copy of anything else.

## More than one browser

Several browsers can use one folder at the same time. What each of them stores is kept, and none sees what the others stored since it opened a site, or for service workers since it started. Chromium's headless shell also opens such a folder, but loses data. WebDriver sessions take a folder for themselves, as with ChromeDriver.

## Chromium's profiles

This browser doesn't read or write them. A folder in which Chromium has run has `Default` or `Local State`; Flashwright uses Chromium for those.
