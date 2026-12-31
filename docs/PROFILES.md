# Profiles

With `--user-data-dir=DIR` the default browser context is kept in `DIR/Flashwright`, and the next browser with that folder has what sites stored. A WebDriver session with `--user-data-dir` in its Chrome options keeps its context the same way. Contexts that a client creates are never kept, nor is anything with `--incognito`, without `--user-data-dir`, for a server that gives each client a browser of its own, or for one with a token.

## What stays

| Kept | Gone with the browser |
| --- | --- |
| Cookies with an expiry | Cookies without one, `sessionStorage` |
| `localStorage`, IndexedDB, Cache Storage, private files (`navigator.storage`) | Permissions that a client granted |
| Service workers and their scripts | What pages had open |
| The HTTP cache, for up to two weeks | |

That is what Chromium's headless shell keeps. On the first navigation that a kept worker controls, the browser asks once more for its script, as Chromium does, and installs it if it's another one.

A killed browser loses at most a second of cookies. Everything else is on disk before a page or client hears that it's stored. Nothing waits for the disk itself, so a power cut can take more.

Per site, about 260 MB can be kept. Larger changes work until the browser ends, and it says so once on standard error.

## Files

| File | Content |
| --- | --- |
| `Cookies` | Cookies, a key for each |
| `Sites/ORIGIN` | Workers, caches, private files and databases of an origin. Characters other than `a-z`, `0-9`, `.` and `-` are written as `%xx`; very long origins are hashed |
| `Sites/ORIGIN.local` | Its `localStorage` |
| `HTTP Cache/TIME/` | The HTTP cache (`cache_shared.blood`). A new one begins after two weeks or 4000 addresses. Cookies matter only to answers with `Vary: Cookie`, so what a session cached counts after it |
| `Lock` | Held while a file is written |

All but the HTTP cache are journals. A change is added at the end, in one write:

```
u32 length of what follows the checksum    u32 its CRC-32C    u64 number
for each key: u32 length of the key, u32 length of its text, the key, the text
```

All numbers are little-endian. An empty text takes a key away, and everything below it (`KEY\n...`). The number is higher than that of every change before, whoever wrote it. A browser that is killed while it writes leaves an incomplete change at the end, which readers ignore and the next writer cuts off. Once a file is more than 4 MB over twice what still counts, it's written anew and put in the old one's place.

The front process writes, before it tells other pages. Pages read a site's file themselves, the first time they need it, and from then on take the changes that come with higher numbers. So a page costs nothing for sites it doesn't open, and the front process holds no copy.

## More than one browser

Several browsers can use one folder at the same time. What each of them stores is kept, and none sees what the others stored since it opened a site. Chromium's headless shell also opens such a folder, but loses data. WebDriver sessions take a folder for themselves, as with ChromeDriver.

## Chromium's profiles

This browser doesn't read or write them. A folder in which Chromium has run has `Default` or `Local State`; Flashwright uses Chromium for those.
