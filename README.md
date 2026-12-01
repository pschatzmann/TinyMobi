# TinyMobi

[![Arduino Library](https://img.shields.io/badge/Arduino-Library-blue.svg)](https://www.arduino.cc/reference/en/libraries/)
[![CMake](https://img.shields.io/badge/CMake-Supported-blue.svg)](https://github.com/pschatzmann/TinyMobi/blob/main/CMakeLists.txt)
[![License: Apache](https://img.shields.io/badge/License-Apache-yellow.svg)](https://opensource.org/licenses/Apache-2.0)

## Introduction

TinyMobi is a header-only MOBI / PalmDOC parser for Arduino and desktop C++.
It is designed for document readers on microcontrollers: the book is streamed
from memory or from an SD card, one record at a time, into a fixed buffer.

## Features

### Small footprint

- Header only: `#include <TinyMobi.h>`, no heap allocation.
- The file is never loaded completely. Headers, metadata and the record table are
  read on demand.
- Text is decompressed one record at a time into a fixed buffer
  (`RecordBufferSize`, default 4096 bytes).
- Works with memory buffers (`MemorySource`) and any seekable file
  (`StreamSource<File>`: SD, LittleFS, FFat, SPIFFS, SdFat).

### Formats and text

- Compression: PalmDOC (LZ77), HUFF/CDIC and uncompressed, with trailing entries
  and multibyte overlap.
- KF8 (AZW3 and hybrid MOBI): the XHTML parts are assembled from the skeleton and
  fragment tables and read like any other text. The output is byte identical to
  KindleUnpack on the test books.
- One text stream for every format: `read()` delivers the book in reading order.
- UTF-8 output; CP1252 books are converted on the fly.
- Markup mode (raw HTML-like book text) or plain text mode (tags removed, block
  tags become newlines, entities decoded).
- Bookmarks: `position()` and `seek()` work with section-based positions.

### Book structure

- Metadata: title, author, publisher, language, date, cover record.
- Table of contents (NCX index): titles, start positions, levels and the tree.
  The start positions are not available for KF8 books (see the limitations).
- Links in the text (`filepos` and `kindle:pos`) resolve to positions with
  `resolveLink()`, also in KF8 books.
- Image references in the text (`<img recindex>` and `kindle:embed`).
- Raw access to any PalmDB record with `readRecord()` and `recordLength()`.
  `imageType()` recognizes JPEG, PNG, GIF and BMP data, so covers can be saved.

### Reader GUI (optional)

Built on TinyMaterialDesign and TinyFonts, see `src/TinyMobi/MobiReaderApp.h`.

- Page-by-page reading with swipe navigation (also from the page margins).
- Tappable links, shown in blue: the table of contents is part of the text. Other
  taps on the page call `onTapPage`. A double tap calls `onDoubleTapPage`, e.g. to
  toggle an immersive mode without getting confused with a tap on a link.
- Headings, images in the text (JPEG, PNG and GIF, tap to view full screen), a title
  bar with the page number, and the JPEG cover on the first page.
- The title bar can be hidden (`setTitleBarVisible()`) and given its own colors
  (`setTitleBarColors()`). The open dialog and the bookmarks can use their own fonts
  (`setDialogTypography()`).
- Optional cover cache (`loadCachedCover` / `storeCachedCover`), because decoding
  a JPEG is slow on a microcontroller. The callbacks get a key per book and screen
  size that can be used as a file name.
- Different screen sizes: `pageStarts()` / `pageIndex()` and `restorePages()` move
  the reading position to a reader of another size. Pages are fitted again when
  they are shown.
- Bookmarks and the way back from a link keep their page numbers. A book opens
  again at its last page: remembered by the reader, or stored by the sketch with
  `loadPosition` / `storePosition` (`ReadingPosition::toBytes()`, e.g. a file per book).
- A system menu with a settings screen: dark mode, navigation buttons, page number.

Limitations (DRM, images are not decoded, and others) are listed in
[Limitations](https://github.com/pschatzmann/TinyMobi/wiki/Limitations).

## Documentation

- [Usage](https://github.com/pschatzmann/TinyMobi/wiki/Usage): opening books, reading text, bookmarks, the table of
  contents, images, the cover, the no-KF8 build, and the Arduino example
- [Desktop build and tests](https://github.com/pschatzmann/TinyMobi/wiki/Desktop): CMake, the test suite, and the
  real books used for testing
- [Reader GUI](https://github.com/pschatzmann/TinyMobi/wiki/GUI): the TinyMaterialDesign reader class and its desktop
  example
- [Running the example on the desktop](https://github.com/pschatzmann/TinyMobi/wiki/Emulator): the Arduino emulator
- [Limitations](https://github.com/pschatzmann/TinyMobi/wiki/Limitations): what is not supported
- [Layout](https://github.com/pschatzmann/TinyMobi/wiki/Layout): the files of the project
- [API reference](https://pschatzmann.github.io/TinyMobi/namespaces.html) Doxygen Class Documentation
- [License](LICENSE)

## Installation in Arduino

You can download the library as zip and call include Library -> zip library. Or you can git clone this project into the Arduino libraries folder e.g. with

```
cd  ~/Documents/Arduino/libraries
git clone https://github.com/pschatzmann/TinyMobi.git
```

I recommend to use git because you can easily update to the latest version just by executing the ```git pull``` command in the project folder.

Then add `#include <TinyMobi.h>` to your sketch. See the [usage guide](https://github.com/pschatzmann/TinyMobi/wiki/Usage) and the `serial-reader` example.

For desktop builds with CMake, see [Desktop build and tests](https://github.com/pschatzmann/TinyMobi/wiki/Desktop).
