# What works and what doesn't yet

The website's landing page is built from the two lists below, so keep each item to one short sentence with a bold name first. Move an item up only once a test proves it. Pass rates are in [CONFORMANCE.md](CONFORMANCE.md), every DevTools gap is in [CDP.md](CDP.md).

## Works

- **JavaScript.** Modern syntax with modules, promises, async functions and generators.
- **Pages.** HTML, CSS with flexbox, grid, tables, 3D transforms and vertical text, web fonts, images and SVG.
- **Output.** PNG and JPEG screenshots, Markdown, HTML, text, links, metadata, tables, PDF and structured extraction.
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
- **MediaSource and WebCodecs.** Players that feed the video element themselves, as most streaming sites do, find neither. Files play: see Details.
- **Stealth.** Pages that block automated browsers will block this one.
- **An audit.** Blood is pre-alpha and its TLS code hasn't been audited, so don't rely on it for secrets.
- **Long WebGL draws.** What a page draws waits until something looks at it (a paint, `readPixels`, a query) and is then drawn together by compiled shaders on up to four threads (`pkg/webgl/c`). One such batch may take **10 seconds**; one that takes longer reports `OUT_OF_MEMORY` and one console warning per context, because its framebuffer may contain partial geometry. On the command line and on x64 processors without AVX2, shaders are interpreted, and each draw is limited to **1.2 seconds** while a context has used less than **2.4 seconds** drawing time, then to **350 ms**, plus an instruction budget.
- **One long built-in call in a worker.** A worker's script leaves the page free, but only between two steps. A single call that takes long, such as a regular expression, `sort()` without a function or `JSON.parse` of a large text, holds the page until it's done.
- **WebGL antialiasing.** There is none, as `getContextAttributes()` tells: edges are not smoothed as they are in Chrome.

## Details

- **Audio and video.** Pages that a client such as Playwright drives fetch, decode and play H.264, VP8, VP9 and AV1 video and MP3, AAC, Opus, Vorbis, FLAC and WAV sound, also through Web Audio, `drawImage` and `texImage2D`. Nothing reaches a speaker. On the command line media is not loaded: the element stays without data and `play()` is rejected.
