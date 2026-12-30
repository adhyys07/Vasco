# Vasco

**Vasco** is a web browser built from scratch in **C++**, made as a learning project. It does its own networking, HTML parsing, CSS, layout and painting, runs JavaScript, and plays video and audio, without using an existing browser engine.

---

## What It Does

1. Fetches pages over **HTTP and HTTPS** (with cookies, caching, redirects, gzip and brotli)
2. Parses **HTML** into a DOM tree
3. Applies **CSS**: selectors, the cascade, flexbox, grid, positioning, transforms, web fonts, animations and Shadow DOM styles (`:host`, `::slotted`, slots)
4. Runs **JavaScript** with QuickJS, including DOM APIs, `fetch`, timers, Web Workers, custom elements and observers
5. Draws **`<canvas>`** 2D graphics (paths, gradients, text, images, `toDataURL`)
6. Shows **`<iframe>`** pages and **SVG** images
7. Plays **`<video>` and `<audio>`** with FFmpeg, including HLS (`.m3u8`) streams and Media Source Extensions for streaming sites
8. Lays out and paints pages in an **SDL2** window. Vasco reuses unchanged content when it can, but redraws the full page for video and animated images.

**You type a URL → Vasco builds the page itself.**

### Browser features

- Tabs, back/forward, reload, zoom and find-in-page
- Incognito windows
- Bookmarks, history (`Ctrl H`), downloads (`Ctrl J`) and a settings page (`about:settings`)
- Password manager: offers to save logins and fills them in later. Passwords are encrypted with your Windows account (`about:passwords`)
- Right-click a video and choose **Picture in picture**. In the floating window, press `Space` to play or pause, `←` or `→` to seek five seconds, and `Esc` to close it.
- Reader view (`F9`) and DevTools (`F12`). DevTools opens a new tab with a snapshot of the console messages, errors and element tree.
- Dark mode for the browser, and an optional dark mode for pages
- When you start Vasco without a URL, it reopens your tabs by default. You can turn this off in `about:settings`. After a crash, Vasco still tries to restore your tabs. Incognito tabs are never saved.
- Built-in ad and tracker blocking
- Extensions (`--load-extension`)
- Sends Google searches to another search engine, and YouTube links to an Invidious front-end (both optional, because Google shows Vasco a CAPTCHA)

### What doesn't work

- Vasco can't play media that requires DRM.
- Big web apps can still render incorrectly or not at all, and some CSS is missing.
- Pages inside `<iframe>`s don't run JavaScript.
- Text inside inline SVG doesn't show, and CSS `skew()` has no effect.

---

## 🛠 Tech Stack

- **Language:** C++17
- **Window and graphics:** SDL2, SDL2_ttf, SDL2_image, FreeType
- **Networking:** OpenSSL (HTTPS), zlib and brotli (compressed pages)
- **JavaScript:** QuickJS-ng
- **Media:** FFmpeg (libavformat, libavcodec, libswscale, libswresample)
- **Build:** CMake + Ninja, MSYS2 UCRT64 on Windows


## Running on Windows

Download the Windows x64 ZIP from the [latest release](https://github.com/adhyys07/Vasco/releases/latest), extract the whole archive, then run `minibrowser.exe`. Keep the DLLs in the same folder as the EXE.

## Building from source

Install the dependencies in an **MSYS2 UCRT64** shell:

```bash
pacman -S --needed mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-cmake mingw-w64-ucrt-x86_64-ninja \
  mingw-w64-ucrt-x86_64-pkgconf mingw-w64-ucrt-x86_64-sdl2-compat mingw-w64-ucrt-x86_64-sdl2-ttf \
  mingw-w64-ucrt-x86_64-sdl2-image mingw-w64-ucrt-x86_64-freetype mingw-w64-ucrt-x86_64-openssl \
  mingw-w64-ucrt-x86_64-zlib mingw-w64-ucrt-x86_64-brotli mingw-w64-ucrt-x86_64-quickjs-ng \
  mingw-w64-ucrt-x86_64-ffmpeg
```

Then build and run (from the same UCRT64 shell, so the DLLs are found):

```bash
git clone https://github.com/adhyys07/Vasco.git
cd Vasco
cmake -S . -B build -G Ninja
cmake --build build -j 2
./build/minibrowser.exe
```

The default build type is `RelWithDebInfo`. A Debug build works too, but big pages get very slow.

To run the tests (unit tests plus a few screenshot checks):

```bash
cd build
ctest --output-on-failure
```

GitHub Actions builds Vasco and runs these tests on every push.

### Command-line options

```bash
./build/minibrowser.exe <url>                       # open a page
./build/minibrowser.exe --incognito                 # private window
./build/minibrowser.exe --dump <url>                # print the page's DOM, no window
./build/minibrowser.exe --screenshot out.png <url>  # save a screenshot and exit
./build/minibrowser.exe --load-extension <folder>   # load an unpacked extension
./build/minibrowser.exe --disable-extensions
```

---

## For Developers

Contributions are welcome!

You can help with:
- CSS and layout features
- Web APIs that sites need (JavaScript in iframes is next)
- Performance on big pages
- Bug fixes and crash reports (please include the URL)

---

## For Transparency

AI (Claude) was used in this project to write, debug and test code, alongside my own work. Changes were reviewed and built before being committed.
