/**
 * @file gui-tests.ino
 * @brief Tests of the reader GUI (TinyMobi/MobiReaderApp.h) with a real book,
 * without a window: reading positions (bookmarks keep their page numbers, a
 * book opens at its last page), taps and double taps on links and the page,
 * and the modal open dialog. Gestures are given to the screen directly.
 * Prints PASS/FAIL per check; the exit code is the number of failures.
 *
 *   SDL_VIDEODRIVER=dummy ./gui-tests
 */
#include <map>
#include <stdio.h>
#include <stdlib.h>

#include <SD.h>
#include <TinyMobi.h>
#include <TinyMobi/MobiReaderApp.h>

#ifndef TINYMOBI_BOOK
#define TINYMOBI_BOOK "/book.mobi"
#endif

File file;
FileMobi<File> doc{StreamSource<File>(file)};
MobiReaderApp<RGB565, FileMobi<File>> gui(DefaultBoard, doc);

int failures = 0;
void check(bool ok, const char* what) {
  printf("%s %s\n", ok ? "PASS" : "FAIL", what);
  if (!ok) ++failures;
}
void skip(const char* what) { printf("SKIP %s\n", what); }

// ---- gestures -------------------------------------------------------------------

void gesture(tinygpu::GestureType type, int16_t x, int16_t y) {
  tinygpu::GestureEvent e;
  e.type = type;
  e.phase = tinygpu::GesturePhase::kEnded;
  e.point = tinygpu::Point{x, y};
  e.startPoint = e.point;
  gui.app().screen().handleGesture(e);
  gui.update();
}
void tap(int16_t x, int16_t y) { gesture(tinygpu::GestureType::kTap, x, y); }
void doubleTap(int16_t x, int16_t y) { gesture(tinygpu::GestureType::kDoubleTap, x, y); }
// longer than a double tap may take: the tap state of a link expires
void waitTapExpired() { delay(800); }

Position shownStart() { return gui.pageStarts()[gui.pageIndex()]; }

// a widget the host presents over the reader
struct HostDialog : public tinymd::Widget<RGB565> {
  void draw(tinygpu::ISurface<RGB565>&) override {}
};
HostDialog hostDialog;

// ---- the places to tap, found on the first pages of the book --------------------

ReadingPosition linkPage;  // a page with a link
int16_t linkX = 20, linkY = -1;
int16_t textX = 0, textY = -1;  // on the text of linkPage, not on a link
const int16_t kMarginX = 2;     // left of the text: the page margins

/// Taps along the left of the text of the first pages: a tap that changes the
/// page is on a link, one that does not on the text.
void findPlaces() {
  const int32_t w = static_cast<int32_t>(gui.app().width());
  const int32_t h = static_cast<int32_t>(gui.app().height());
  gui.goTo(Position(0, 0));
  for (int page = 0; page < 6 && linkY < 0; ++page) {
    const ReadingPosition here = gui.readingPosition();
    for (int32_t y = 60; y < h - 10 && linkY < 0; y += 3) {
      tap(static_cast<int16_t>(linkX), static_cast<int16_t>(y));
      if (gui.app().screen().presentedDialog() != nullptr) {  // an image: closed again
        gui.app().screen().dismissDialog();
        gui.update();
      }
      if (!(gui.readingPosition().starts.back() == here.starts.back()) || gui.isCoverShown()) {
        linkPage = here;
        linkY = static_cast<int16_t>(y);
      }
      gui.showPosition(here);
    }
    if (linkY < 0) gui.next();
  }
  if (linkY < 0) return;
  // on the text but not on a link: right on the line of the link is the end of
  // most entries; else any other point of the page that stays
  const int16_t candidates[][2] = {{static_cast<int16_t>(w - 12), linkY},
                                   {static_cast<int16_t>(w - 12), static_cast<int16_t>(h / 2)},
                                   {static_cast<int16_t>(w / 2), static_cast<int16_t>(h - 20)}};
  for (const auto& c : candidates) {
    gui.showPosition(linkPage);
    tap(c[0], c[1]);
    const bool stayed = gui.readingPosition().starts.back() == linkPage.starts.back() &&
                        gui.app().screen().presentedDialog() == nullptr;
    gui.showPosition(linkPage);
    if (stayed) {
      textX = c[0];
      textY = c[1];
      return;
    }
  }
}

// ---- tests ------------------------------------------------------------------------

void testBytes() {
  ReadingPosition p;
  p.starts = {Position(1, 2), Position(3, 400000)};
  p.firstNumber = 17;
  p.cover = true;
  const std::vector<uint8_t> bytes = p.toBytes();
  ReadingPosition q;
  check(q.fromBytes(bytes.data(), bytes.size()), "ReadingPosition bytes are read");
  check(q.starts == p.starts && q.firstNumber == 17 && q.cover && q.pageNumber() == 18,
        "ReadingPosition bytes: the same position");
  ReadingPosition r;
  check(!r.fromBytes(bytes.data(), bytes.size() - 1) && !r.valid(), "ReadingPosition: cut data is refused");
  std::vector<uint8_t> bad = bytes;
  bad[0] ^= 0xFF;
  check(!r.fromBytes(bad.data(), bad.size()), "ReadingPosition: other data is refused");
}

void testPositions() {
  gui.goTo(Position(0, 0));
  for (int i = 0; i < 6 && gui.hasNext(); ++i) gui.next();
  if (gui.pageNumber() < 7) {
    skip("reading positions: the book has fewer than 7 pages");
    return;
  }
  const uint32_t number = gui.pageNumber();
  const Position start = shownStart();
  const ReadingPosition mark = gui.readingPosition();  // what a bookmark keeps
  check(mark.pageNumber() == number, "a position has the page number");

  // a bookmark is shown with its number (before: 1), and the page before it too
  gui.goTo(Position(0, 0));
  check(gui.pageNumber() == 1, "goTo starts at page 1");
  gui.showPosition(mark);
  check(gui.pageNumber() == number && shownStart() == start, "bookmark: the page with its number");
  gui.previous();
  check(gui.pageNumber() == number - 1, "bookmark: the page before it has its number");
  gui.next();

  // a position with only the last pages keeps the numbers (bookmarks keep 64)
  const ReadingPosition two = gui.readingPosition(2);
  check(two.starts.size() == 2 && two.firstNumber == number - 1, "position of the last 2 pages");
  gui.goTo(Position(0, 0));
  gui.showPosition(two);
  check(gui.pageNumber() == number && shownStart() == start, "short position: the page with its number");

  // the same book opened again: its last page (remembered by the reader)
  gui.showPosition(mark);
  gui.loadBook();
  check(gui.pageNumber() == number && shownStart() == start, "reopened book: at its last page");

  // the last page on the cover: opened again on the cover
  if (gui.hasCover()) {
    gui.goTo(Position(0, 0));
    gui.showCover();
    gui.loadBook();
    check(gui.isCoverShown(), "reopened book: at the cover");
  }

  // with storage (e.g. a file per book): stored on each page, loaded first
  std::map<std::string, std::vector<uint8_t>> files;
  int stores = 0;
  gui.storePosition = [&](const std::string& key, const ReadingPosition& pos) {
    files[key] = pos.toBytes();
    ++stores;
  };
  gui.loadPosition = [&](const std::string& key, ReadingPosition& pos) {
    auto it = files.find(key);
    return it != files.end() && pos.fromBytes(it->second.data(), it->second.size());
  };
  gui.showPosition(mark);
  check(stores > 0 && files.count(gui.positionKey()) == 1, "storePosition: called with the key of the book");
  const int before = stores;
  gui.showPosition(mark);
  check(stores == before, "storePosition: not called again for the same page");
  gui.previous();
  // as after a restart: what the storage has (another page than the reader remembers)
  const std::vector<uint8_t> stored = files[gui.positionKey()];
  gui.showPosition(mark);
  files[gui.positionKey()] = stored;
  gui.loadBook();
  check(gui.pageNumber() == number - 1, "reopened book: at the page from loadPosition");
  gui.storePosition = nullptr;
  gui.loadPosition = nullptr;
}

void testTaps(int& taps, int& doubleTaps) {
  if (linkY < 0 || textY < 0) {
    skip("taps: no link (and text next to it) found on the first pages");
    return;
  }
  // a tap on a link follows it and is no page tap
  gui.showPosition(linkPage);
  waitTapExpired();
  const int tapsBefore = taps;
  tap(linkX, linkY);
  check(!(shownStart() == linkPage.starts.back()) || gui.isCoverShown(), "tap on a link follows it");
  check(taps == tapsBefore && doubleTaps == 0, "tap on a link: no onTapPage, no onDoubleTapPage");

  // link tap, then the quick second tap in the margin or on the text: no double tap
  gui.showPosition(linkPage);
  waitTapExpired();
  tap(linkX, linkY);
  doubleTap(kMarginX, textY);
  check(doubleTaps == 0, "link tap + double tap in the margin: no onDoubleTapPage");
  gui.showPosition(linkPage);
  waitTapExpired();
  tap(linkX, linkY);
  doubleTap(textX, textY);
  check(doubleTaps == 0, "link tap + double tap on the text: no onDoubleTapPage");

  // a double tap on the text and in the margin
  gui.showPosition(linkPage);
  waitTapExpired();
  tap(textX, textY);
  doubleTap(textX, textY);
  check(doubleTaps == 1, "double tap on the text: onDoubleTapPage");
  waitTapExpired();
  tap(kMarginX, textY);
  doubleTap(kMarginX, textY);
  check(doubleTaps == 2, "double tap in the margin: onDoubleTapPage");

  // a quick tap on a link right after another tap follows the link
  gui.showPosition(linkPage);
  waitTapExpired();
  tap(textX, textY);
  doubleTap(linkX, linkY);
  check(!(shownStart() == linkPage.starts.back()) || gui.isCoverShown(), "tap + quick tap on a link: follows it");
  check(doubleTaps == 2, "tap + quick tap on a link: no onDoubleTapPage");

  // the state of a link tap expires
  gui.showPosition(linkPage);
  waitTapExpired();
  tap(linkX, linkY);
  gui.showPosition(linkPage);
  waitTapExpired();
  tap(textX, textY);
  doubleTap(textX, textY);
  check(doubleTaps == 3, "double tap long after a link tap: onDoubleTapPage");
}

void testModalDialog(int& closes) {
  // the host replaces the modal dialog: it is not open, and not dismissed by the reader
  gui.openFileDialog();
  gui.update();
  check(gui.isFileDialogOpen() && gui.app().screen().presentedDialog() != nullptr, "modal dialog open");
  gui.app().screen().presentDialog(hostDialog);
  check(!gui.isFileDialogOpen(), "replaced by the host: not open");
  gui.closeFileDialog();
  check(gui.app().screen().presentedDialog() == &hostDialog, "closeFileDialog keeps the host's dialog");
  gui.app().screen().dismissDialog();
  gui.update();

  // dismissed by the host: the page reacts to gestures again
  gui.openFileDialog();
  gui.update();
  gui.app().screen().dismissDialog();
  gui.update();
  check(!gui.isFileDialogOpen(), "dismissed by the host: not open");
  gui.goTo(Position(0, 0));
  const uint32_t number = gui.pageNumber();
  gesture(tinygpu::GestureType::kSwipeLeft, kMarginX, 200);
  check(gui.pageNumber() == number + 1 || !gui.hasNext(), "after that a swipe turns the page");
  check(closes == 0, "onClose not called");
}

void setup() {
  SD.begin(SS);
  file = SD.open(TINYMOBI_BOOK);
  if (!file || doc.open() != Error::None) {
    printf("cannot open the book %s\n", TINYMOBI_BOOK);
    exit(100);
  }
  gui.modalFileDialog = true;
  gui.begin();
  int taps = 0, doubleTaps = 0, closes = 0;
  gui.onClose = [&]() { ++closes; };
  findPlaces();
  gui.onTapPage = [&]() { ++taps; };
  gui.onDoubleTapPage = [&]() { ++doubleTaps; };

  testBytes();
  testPositions();
  testTaps(taps, doubleTaps);
  testModalDialog(closes);

  printf("%d failure(s)\n", failures);
  exit(failures);
}

void loop() {}
