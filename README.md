# Flashwright Browser

The headless browser that [Flashwright](https://github.com/xcodebeast/flashwright) runs tests on by default. It speaks the Chrome DevTools Protocol over a pipe, starts in about 20 milliseconds and comes as one file, with no Chromium inside.

It's a fork of [Blood Browser](https://github.com/context-dot-dev/blood-browser), which wrote the engine: HTML, CSS, layout, JavaScript, network and the DevTools protocol, all in [Blood](https://github.com/anomalyco/blood). Thank you to its authors. This project is independent and isn't affiliated with or endorsed by them.

You don't install it yourself: `npx flashwright install` downloads the right build.

## What differs from Blood Browser

- Clearing a site's storage also clears the copies of its IndexedDB databases that new pages start from, so a test never sees another test's data.
- Tests can change how fast animations run, or hold them still, with `Animation.setPlaybackRate`. Flashwright's `instantAnimations` option uses it.
- A blocked request fails with the same error text as in Chromium.
- Releases are made for Flashwright. The website and the npm, Docker and MCP packages aren't part of the fork.

[packaging/flashwright](packaging/flashwright/README.md) explains how the fork is merged, built and released.

## Where it runs

| System | Needs |
|---|---|
| Linux x64 | glibc 2.28 or later |
| Linux arm64 | Armv8.2 with dot-product instructions, glibc 2.28 or later |
| macOS 15 or later | Apple silicon, or an Intel processor with AVX2 |
| Windows x64 | Windows 10 or later, tested on Windows Server 2025 |

On other systems, Flashwright uses Chromium.

## What to know

- It's young software and nobody has audited its security. Its worker processes [aren't a sandbox](SECURITY.md), except on Linux [when you ask for one](docs/SANDBOX.md), which is weaker than Chromium's. Use it for pages you trust, such as your own app under test.
- It isn't Chromium. Pages can behave differently than they do in Chrome. [Conformance](docs/CONFORMANCE.md) has the measured results, and `channel: 'chromium-headless-shell'` runs a Flashwright project on Chromium.
- It shows [windows on the desktop](docs/HEADED.md) on Linux so far.

## Build it

```sh
./install.sh build
```

It needs Linux or macOS, Clang 16 or later, and about 20 GB of memory and swap together. The program is called `blood-browser`, as in the original.

## Licence

[MIT](LICENSE), like the original. [THIRD-PARTY.md](THIRD-PARTY.md) lists what comes from others.
