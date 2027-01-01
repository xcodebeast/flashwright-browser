# What works and what doesn't yet

The website's landing page is built from the two lists below, so keep each item to one short sentence with a bold name first. Move an item up only once a test proves it. Pass rates are in [CONFORMANCE.md](CONFORMANCE.md), every DevTools gap is in [CDP.md](CDP.md).

## Works

- **JavaScript.** Modern syntax with modules, promises, async functions and generators.
- **Pages.** HTML, CSS with flexbox, grid, tables, 3D transforms and vertical text, web fonts, images and SVG.
- **Output.** PNG and JPEG screenshots, Markdown, HTML, text, links, metadata, tables, PDF and structured extraction.
- **Audio and video.** Files, streams from scripts (hls.js, dash.js, Shaka), subtitles, Web Audio, calls, recordings and WebCodecs, with VP8, VP9, AV1, MP3, Opus, Vorbis and FLAC. Nothing comes out of a speaker.
- **Not H.264 and AAC.** Both are patented, so we don't ship them, like every build of Chromium without Google's licences. Pages get the same answers there as in such a build: `canPlayType` says no, and a file with only these ends with `MEDIA_ERR_SRC_NOT_SUPPORTED`. A client hears of it: [CDP.md](CDP.md#codecs-only-chromium-has).
- **Actions.** Click, type, press, hover, select, scroll, wait and run scripts before reading a page.
- **Network.** HTTP and HTTPS, cookies, compression, and HTTP, HTTPS and SOCKS5 proxies.
- **Playwright and Puppeteer.** Common scripts run unmodified over the Chrome DevTools Protocol, with isolated script worlds, workers, popups and downloads.
- **Selenium.** Scripts run over WebDriver.
- **WebDriver BiDi.** Navigation, scripts, console messages, downloads, workers and network interception, from Selenium and Puppeteer.
- **Agent.** Use explicit commands or ask a local model to read a page through llama.cpp or Ollama.
- **Saved scripts.** Run JavaScript files with the page API without a model.
- **MCP server.** Connect Claude Code, Codex or Cursor over standard I/O, or use Streamable HTTP.
- **HTTP service.** Return several outputs from a single page load, with optional bearer authentication.

## Not yet

- **Tagged PDF.** Use `pdf --tagged-pdf`, `tagged_pdf: true` on `/v1/pdf`, or `generateTaggedPDF: true` in CDP to include a basic text structure for headings, paragraphs and table cells. It follows paint order, skips repeated headers and opacity layers, and does not describe images or provide complete reading order. By default PDFs carry the document language but no structure tree.
- **Looking exactly like Chrome.** Many pages still differ from Chrome in layout or detail.
- **All of WebDriver.** Some of the standard's own tests that Chrome passes still fail here.
- **Live service tests.** Hosted model providers and paid search APIs were tested with local responses only.
- **All of DevTools.** Traces contain fewer events than Chrome’s, and JavaScript coverage works by function, not by block.
- **All of media.** Encrypted media, HLS without a script and HEVC aren't there. Calls use VP8 and Opus only. Recordings are WebM or Matroska with VP8 or VP9, or MP4 with VP9, and Opus. `VideoEncoder` writes VP8 and VP9, but neither AV1 nor VP9 with ten bits, and `isConfigSupported()` says so.
- **Stealth.** Pages that block automated browsers will block this one.
- **An audit.** Blood is pre-alpha and its TLS code hasn't been audited, so don't rely on it for secrets.
- **Long WebGL draws.** What a page draws waits until something looks at it (a paint, `readPixels`, a query) and is then drawn together by compiled shaders on up to four threads (`pkg/webgl/c`). It may take as long as it needs, as in Chromium: the page waits. Only where the script that draws has a time limit (`evaluate` on the command line, for example) does a draw end with it, and then reports `OUT_OF_MEMORY` and one console warning per context, because its framebuffer may contain partial geometry. On the command line and on x64 processors without AVX2, shaders are interpreted, which takes many times longer.
- **WebGL limits.** Canvases are antialiased with four samples, as Chromium draws them without a GPU. Compressed textures and anisotropic filtering are missing, and some limits are lower than Chromium's: 16 texture units for a shader (Chromium 32), 16 varying vectors (31) and uniform blocks of 16 KB (64 KB).
- **One long built-in call in a worker.** A worker's script leaves the page free, but only between two steps. A single call that takes long, such as a regular expression, `sort()` without a function or `JSON.parse` of a large text, holds the page until it's done.
- **Objects of another tab.** A `blob:` address that another tab of the same site made isn't found.
- **A frame's canvas in a worker of the page.** `postMessage` refuses an `OffscreenCanvas` that a script of another document made with `transferControlToOffscreen()`. The document that has the canvas can hand it to a worker of its own.

## Details

- **Audio and video.** Media is loaded and played only while a client is connected, by Playwright, Puppeteer or WebDriver for example. For a single screenshot from the command line a page shows its player and its cover, and `play()` waits.
