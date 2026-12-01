#pragma once
/**
 * @file MobiReaderApp.h
 * @brief A page-by-page book reader GUI for TinyMaterialDesign.
 *
 * This header is optional: it needs TinyMaterialDesign, TinyGPU and TinyJPEG
 * in addition to TinyMobi.h. TinyMobi.h itself does not depend on them.
 */
#include <stdio.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "TinyFonts/Fonts/Lato10.h"
#include "TinyFonts/Fonts/Lato16.h"
#include "TinyFonts/Fonts/Lato32.h"
#include "TinyFonts/Fonts/Lato8.h"
#include "TinyFonts/Integrations/TinyGPU.h"
#include "TinyMaterialDesign.h"
#include "TinyMobi.h"
#include "TinyMobi/MobiReaderCover.h"
#include "TinyMobi/MobiReaderImage.h"

namespace tinymobi {

/**
 * @brief A reading position of MobiReaderApp: the starts of the pages up to the
 * shown one (the last is its start), the page number of the first of them and
 * whether the cover is shown. Used for the bookmarks, for going back from a
 * link and for the last page of a book; toBytes() and fromBytes() store it
 * (e.g. in a file).
 */
struct ReadingPosition {
  std::vector<Position> starts;
  uint32_t firstNumber = 1;  ///< the page number of starts[0]
  bool cover = false;

  /// \brief True if it has a page.
  bool valid() const { return !starts.empty() && firstNumber >= 1; }
  /// \brief The number of the page (the last start).
  uint32_t pageNumber() const { return firstNumber + static_cast<uint32_t>(starts.size()) - 1; }

  /// \brief The position as bytes (little endian), see fromBytes().
  std::vector<uint8_t> toBytes() const {
    std::vector<uint8_t> out;
    out.reserve(16 + 8 * starts.size());
    auto put = [&out](uint32_t v) {
      for (int i = 0; i < 4; ++i) out.push_back(static_cast<uint8_t>(v >> (8 * i)));
    };
    put(kMagic);
    put(firstNumber);
    put(cover ? 1u : 0u);
    put(static_cast<uint32_t>(starts.size()));
    for (const Position& p : starts) {
      put(p.section);
      put(p.offset);
    }
    return out;
  }

  /// \brief Reads a position written by toBytes(). Returns false (and leaves
  /// the position unchanged) if the data is not one.
  bool fromBytes(const uint8_t* data, size_t size) {
    size_t at = 0;
    auto get = [&](uint32_t& v) {
      if (at + 4 > size) return false;
      v = static_cast<uint32_t>(data[at]) | static_cast<uint32_t>(data[at + 1]) << 8 |
          static_cast<uint32_t>(data[at + 2]) << 16 | static_cast<uint32_t>(data[at + 3]) << 24;
      at += 4;
      return true;
    };
    uint32_t magic = 0, first = 0, flags = 0, count = 0;
    if (data == nullptr || !get(magic) || magic != kMagic || !get(first) || !get(flags) || !get(count)) return false;
    if (first == 0 || count == 0 || count > kMaxStarts || size != at + 8 * static_cast<size_t>(count)) return false;
    std::vector<Position> read(count);
    for (Position& p : read) {
      get(p.section);
      get(p.offset);
    }
    starts = std::move(read);
    firstNumber = first;
    cover = (flags & 1u) != 0;
    return true;
  }

  static constexpr uint32_t kMagic = 0x31505254;  // "TRP1"
  static constexpr uint32_t kMaxStarts = 4096;    // see MobiReaderApp::kMaxPages
};

/**
 * @brief The book reader GUI for TinyMaterialDesign: a full screen JPEG cover,
 * then the book text one page at a time.
 *
 * - Cover: the JPEG cover of the book (if it has one), shown full screen before
 *   the first page. A tap or a swipe to the left opens the text.
 * - Text: a title bar with the book title, the page number (optional, see the
 *   settings) and a system menu (the menu icon in the title bar), and the text
 *   of the page. Images in the text are shown scaled to the text width, and a tap
 *   shows one full screen. Pages are turned by swiping left (next) and right
 *   (previous). The Previous and Next buttons are optional (see the settings).
 * - System menu: "Go to start", "Bookmarks" (add the shown page, jump to saved
 *   bookmarks), "Settings", "About" (author, publisher and language) and, if
 *   onClose is set, "Close". The table of contents is part of the text: its
 *   links jump to the chapters (see TextMode::PlainLinks).
 * - Settings: dark mode (on by default) and navigation buttons (off by default).
 *
 * The page text is read from the document with read() in plain text mode and
 * cut so that it fits the text area. Each page start is remembered, so
 * previous() works after next(). goTo() starts a new page sequence, e.g. at a
 * table of contents entry.
 *
 * Usage:
 * @code
 *   FileMobi<File> doc{StreamSource<File>(file)};
 *   MobiReaderApp<RGB565, FileMobi<File>> gui(DefaultBoard, doc);
 *
 * A landscape panel can show the UI rotated by 90 degrees (portrait). Wrap the
 * board in TinyGPU's LCDBoardRotated, which rotates in hardware if the display
 * driver supports it and in software otherwise:
 *   tinygpu::LCDBoardRotated rotated(DefaultBoard);
 *   MobiReaderApp<RGB565, FileMobi<File>> gui(rotated, doc);
 *
 *   void setup() {
 *     doc.open();   // the document must be open
 *     gui.begin();
 *   }
 *   void loop() { gui.update(); }
 * @endcode
 *
 * Limitations: the text pages are not scrolled. A single word that is taller
 * than the text area is clipped. At most kMaxPages pages can be reached.
 * Bookmarks are kept for the session only. Links that cannot be resolved are
 * shown as plain text.
 */
template <typename RGB_T = TINYMD_DEFAULT_RGB_T, typename Doc = MemoryMobi>
class MobiReaderApp {
 public:
  /// \brief Number of page starts that are remembered (pages reachable by previous()).
  static constexpr size_t kMaxPages = 4096;  // page starts remembered (8 bytes each)
  /// \brief Text read as the candidate for one page, before it is fitted to the screen.
  static constexpr size_t kPageBytes = 2000;

  /// \brief Called when the user chooses "Close" in the system menu. The item is
  /// only shown when this callback is set.
  std::function<void()> onClose;

  /// \brief Lists the entries of a folder for the open dialog. Set by the sketch.
  std::function<std::vector<tinymd::FileEntry>(const std::string& dir)> listFiles;

  /// \brief Opens the book at path into the document (e.g. file = SD.open(path);
  /// return doc.open() == Error::None). Set by the sketch.
  std::function<bool(const std::string& path)> openBook;

  /// \brief Optional cache of the decoded covers (see MobiCover::loadCached):
  /// e.g. a file per key, as decoding a JPEG is slow on a microcontroller. The
  /// key identifies the book and the screen size.
  std::function<bool(const std::string& key, tinygpu::Surface<RGB_T>& cover)> loadCachedCover;
  std::function<void(const std::string& key, const tinygpu::Surface<RGB_T>& cover)> storeCachedCover;

  /// \brief Optional storage of the last reading position of each book (e.g. a
  /// file per key with pos.toBytes()), so a book opens at its last page also
  /// after a restart. key identifies the book. Without it, the reader remembers
  /// the last page of the recently opened books while it exists.
  /// storePosition is called when the shown page changes.
  std::function<bool(const std::string& key, ReadingPosition& pos)> loadPosition;
  std::function<void(const std::string& key, const ReadingPosition& pos)> storePosition;

  /// \brief The folder the open dialog starts in.
  std::string libraryDir = "/";

  /// \brief The extensions of the books in the open dialog, e.g. ".mobi,.azw3".
  std::string bookExtensions = ".mobi,.azw,.azw3,.prc";

  /// \brief The title of the open dialog.
  std::string fileDialogTitle = "Open book";

  /// \brief Shows the open dialog modally over the whole screen (on a scrim),
  /// like the dialogs of a system, instead of below the title bar. It always has
  /// a Cancel: when no book is open, Cancel also closes the reader (onClose, if
  /// set; otherwise the empty reader with its menu is shown). Read in begin():
  /// changes after begin() have no effect.
  bool modalFileDialog = false;

  /// \brief True while the open dialog is shown.
  bool isFileDialogOpen() const {
    // the modal dialog is open while the screen presents it (not replaced by the host)
    return fileDialogOpen_ && (!modal_ || modalPresented());
  }

  /// \brief Creates the GUI on a board (e.g. DefaultBoard) for an open document,
  /// which must outlive the GUI. The cover is decoded in begin().
  MobiReaderApp(tinygpu::LCDBoard& board, Doc& doc)
      : doc_(doc),
        app_(board, darkTheme_),
        prev_(tinymd::Bounds(), "Previous", tinymd::ButtonVariant::kTonal),
        next_(tinymd::Bounds(), "Next", tinymd::ButtonVariant::kTonal) {}

  /// \brief Builds the GUI. If the document is open, its first page is shown;
  /// otherwise the open dialog is shown.
  void begin() {
    // the themes use the TinyFonts fonts (the themes must be set before the app starts)
    // small screens use the smaller Lato sizes: body text as the label font, titles as the body font
    const bool small = app_.width() < 200 || app_.height() < 240;
    const tinymd::Typography<RGB_T> fonts = small ? tinymd::Typography<RGB_T>{&labelFont_, &labelFont_, &bodyFont_, &headlineFont_}
                                                  : tinymd::Typography<RGB_T>{&labelFont_, &bodyFont_, &titleFont_, &headlineFont_};
    darkTheme_.typography = fonts;
    lightTheme_.typography = fonts;
    app_.screen().setTheme(dark_ ? darkTheme_ : lightTheme_);  // the screen has its own copy
    app_.begin();
    tinymd::Screen<RGB_T>& screen = app_.screen();
    text_.setRole(tinymd::TypographyRole::kBody);
    text_.onImage = [this](uint32_t record) {
      noteFollowed();
      openImage(record);
    };
    imageView_.onClose = [this]() { app_.screen().dismissDialog(); };
    text_.onLink = [this](const std::string& target) {
      noteFollowed();
      Position p;
      if (!doc_.resolveLink(target.c_str(), p)) return;
      if (history_.size() < kMaxHistory) {
        // the pages up to the shown one: back returns to it with its page number,
        // and the pages before it can be turned to again (e.g. the table of contents)
        ReadingPosition j = readingPosition(kMaxPages);
        // the memory stays bounded: the oldest jumps are dropped
        size_t total = j.starts.size();
        for (const ReadingPosition& h : history_) total += h.starts.size();
        while (!history_.empty() && total > kMaxHistoryStarts) {
          total -= history_.front().starts.size();
          history_.erase(history_.begin());
        }
        history_.push_back(std::move(j));
      }
      goTo(p);
    };
    text_.onSwipe = [this](bool toNext) {
      if (toNext) {
        next();
      } else {
        previous();
      }
    };
    prev_.onClick = [this]() { previous(); };
    next_.onClick = [this]() { next(); };
    prev_.visible = buttonsVisible_;
    next_.visible = buttonsVisible_;
    buildTitleBar();
    buildMenu();
    buildSettings();
    cover_.view.onNext = [this]() { next(); };
    text_.onTap = [this]() {
      if (onTapPage) onTapPage();
    };
    swipeArea_.onTap = [this]() {
      if (onTapPage) onTapPage();
    };
    text_.onDoubleTap = [this]() {
      if (onDoubleTapPage) onDoubleTapPage();
    };
    swipeArea_.onDoubleTap = [this]() {
      if (takeFollowed()) return;  // the first tap followed a link
      if (onDoubleTapPage) onDoubleTapPage();
    };
    text_.takeFollowed = [this]() { return takeFollowed(); };
    text_.linkColor = PageTextBlock::linkColorFor(dark_);
    swipeArea_.onSwipe = [this](bool toNext) {
      if (toNext) {
        next();
      } else {
        previous();
      }
    };
    screen.addWidget(swipeArea_);  // below the text: swipes that start in its margins
    screen.addWidget(text_);
    screen.addWidget(prev_);
    screen.addWidget(next_);
    screen.addWidget(cover_.view);
    screen.addWidget(menuButton_);
    screen_ = &screen;
    lastW_ = app_.width();
    lastH_ = app_.height();
    modal_ = modalFileDialog;  // fixed from here on (see modalFileDialog)
    if (modal_) {
      modalHost_.inner = &fileDialog_.panel();
    } else {
      screen.addFixedWidget(fileDialog_.panel());
      fileDialog_.panel().visible = false;
    }
    layout();
    if (doc_.isOpen()) {
      loadBook();
    } else {
      openFileDialog();
    }
  }

  /// \brief Shows the open dialog: the books of libraryDir. Tapping a book opens it.
  /// Cancel is shown when a book is open.
  void openFileDialog() {
    fileDialog_.listDirectory = listFiles;
    fileDialog_.onSelect = [this](const std::string& path) {
      closeFileDialog();
      if (openBook && openBook(path)) {
        loadBook();
      } else if (!doc_.isOpen()) {
        // the dialog rebuilds its rows, so it is shown again on the next update()
        reopenDialog_ = true;
      }
    };
    if (doc_.isOpen()) {
      fileDialog_.onCancel = [this]() { closeFileDialog(); };
    } else if (modal_) {
      // the modal dialog covers the title bar: Cancel is the only way out.
      // onClose is called by update(), not from the button of the dialog: it
      // may delete the reader (and with it the dialog)
      fileDialog_.onCancel = [this]() {
        closeFileDialog();
        closeRequested_ = true;
      };
    } else {
      fileDialog_.onCancel = std::function<void()>();
    }
    fileDialog_.setTheme(dialogTheme());
    fileDialogOpen_ = true;
    showFileDialog(libraryDir);
    // modal: over the whole screen; otherwise a fixed widget below the title
    // bar, whose menu stays usable
    if (modal_) app_.screen().presentDialog(modalHost_);
    setPageInputEnabled(false);
    app_.screen().invalidate();
  }

  /// \brief Hides the open dialog (e.g. when the menu is opened).
  void closeFileDialog() {
    // only the own dialog: the host may have replaced it with another one
    if (modal_ && modalPresented()) app_.screen().dismissDialog();
    hideFileDialog();
    app_.screen().invalidate();
  }

  /// \brief Shows the book of the document: its title, cover, bookmarks
  /// and first page. Called after a book has been opened.
  void loadBook() {
    doc_.setTextMode(TextMode::PlainLinks);
    const Metadata& md = doc_.metadata();
    bookTitle_ = md.title[0] != 0 ? md.title : "Book";
    aboutText_ = std::string("Author: ") + md.author + "\nPublisher: " + md.publisher + "\nLanguage: " + md.language;
    coverShown_ = false;
    cover_.loadCached = loadCachedCover;
    cover_.storeCached = storeCachedCover;
    cover_.load(doc_, app_.width(), app_.height());
    bookmarks_.clear();
    history_.clear();
    imageCache_.clear();
    layout();
    // a book that was read before opens at its last page
    bookKey_.clear();  // nothing is remembered while the book is loaded
    const std::string key = bookKey();
    ReadingPosition last;
    if (findPosition(key, last)) {
      showPosition(last);
    } else {
      goTo(Position(0, 0));
      if (cover_.has()) showCover();
    }
    bookKey_ = key;
    rememberPosition();
  }

  /// \brief Call from loop(): handles touch input and redraws when needed.
  void update() {
    if (reopenDialog_) {
      reopenDialog_ = false;
      openFileDialog();
    }
    // a folder change that was not applied yet (e.g. a row chosen with click())
    if (fileDialog_.poll()) app_.screen().invalidate();
    app_.update();
    if (app_.width() != lastW_ || app_.height() != lastH_) resized();
    if (modal_ && fileDialogOpen_ && !modalPresented()) {
      // the screen no longer presents the dialog (dismissed or replaced by the host)
      hideFileDialog();
    }
    if (closeRequested_) {
      // the last thing done here: onClose may delete the reader
      closeRequested_ = false;
      const std::function<void()> close = onClose;  // onClose may be destroyed with the reader
      if (close) close();
    }
  }

  /// \brief Shows the next page, if there is one.
  void next() {
    if (coverShown_) {
      coverShown_ = false;
      showPage(0);
    } else if (hasNext()) {
      showPage(current_ + 1);
    }
  }

  /// \brief Shows the previous page, if there is one.
  void previous() {
    if (coverShown_) return;
    if (current_ == 0 && !history_.empty()) {
      // back from a followed link: the page it was followed from, with its number
      ReadingPosition j = std::move(history_.back());
      history_.pop_back();
      showPosition(j);
    } else if (current_ == 0 && cover_.has()) {
      showCover();
    } else if (hasPrevious()) {
      showPage(current_ - 1);
    }
  }

  /// \brief Starts a new page sequence at position p (e.g. a table of contents entry).
  /// Its pages are numbered from 1 (the number of a position in the book is
  /// only known when the pages before it were turned).
  void goTo(Position p) {
    starts_.assign(1, p);
    base_ = 0;
    coverShown_ = false;
    showPage(0);
  }

  /// \brief The shown page with the pages before it (at most maxStarts) and
  /// its page number, e.g. to show it again with showPosition().
  ReadingPosition readingPosition(size_t maxStarts = kPositionStarts) const {
    ReadingPosition r;
    if (starts_.empty() || maxStarts == 0) return r;
    const size_t end = std::min<size_t>(current_ + 1, starts_.size());
    const size_t from = end > maxStarts ? end - maxStarts : 0;
    r.starts.assign(starts_.begin() + static_cast<std::ptrdiff_t>(from),
                    starts_.begin() + static_cast<std::ptrdiff_t>(end));
    r.firstNumber = base_ + static_cast<uint32_t>(from) + 1;
    r.cover = coverShown_;
    return r;
  }

  /// \brief Shows a position of readingPosition() (of the open book), with
  /// its page number. Pages made for another size are fitted again.
  void showPosition(const ReadingPosition& pos) {
    if (!pos.valid()) return;
    starts_ = pos.starts;
    if (starts_.size() > kMaxPages) starts_.resize(kMaxPages);
    base_ = pos.firstNumber - 1;
    coverShown_ = false;
    showPage(static_cast<uint32_t>(starts_.size() - 1));
    if (pos.cover && cover_.has()) showCover();
  }

  /// \brief The key of the open book for loadPosition and storePosition.
  const std::string& positionKey() const { return bookKey_; }

  /// \brief True if there is a page after the shown one.
  bool hasNext() const { return coverShown_ ? !starts_.empty() : current_ + 1 < starts_.size(); }
  /// \brief True if there is a page before the shown one.
  bool hasPrevious() const {
    return !coverShown_ && (current_ > 0 || cover_.has() || !history_.empty());
  }

  /// \brief True if the open book has a JPEG cover that could be decoded.
  bool hasCover() const { return cover_.has(); }

  /// \brief The text of the shown page (the text as drawn, without link markers).
  std::string pageText() const { return text_.text(); }

  /// \brief The number of the shown page, starting with 1.
  uint32_t pageNumber() const { return base_ + current_ + 1; }

  /// \brief Shows the cover page (if the book has a JPEG cover).
  void showCover() {
    coverShown_ = true;
    updateVisibility();
    rememberPosition();
  }

  /// \brief True if the screen uses the dark theme (the default).
  bool isDark() const { return dark_; }

  /// \brief Switches between the dark and the light theme.
  void setDark(bool dark) {
    dark_ = dark;
    text_.linkColor = PageTextBlock::linkColorFor(dark);
    const MaterialTheme<RGB_T>& theme = dark ? darkTheme_ : lightTheme_;
    app_.screen().setTheme(theme);
    settings_.setTheme(theme);
    applyDialogTheme();  // also to an open dialog (after the screen theme)
    app_.screen().invalidate();
  }

  /// \brief The fonts of the open dialog and the bookmarks (by
  /// default the fonts of the reader), e.g. those of the other dialogs of a
  /// system. The page text keeps the fonts of the reader.
  void setDialogTypography(const tinymd::Typography<RGB_T>& typography) {
    dialogTypography_ = typography;
    hasDialogTypography_ = true;
    applyDialogTheme();
    app_.screen().invalidate();
  }

  /// \brief Colors of the title bar (e.g. to match other apps: the primary color
  /// with its text color). Call after begin(); by default the bar has the
  /// surface colors of the theme.
  void setTitleBarColors(RGB_T background, RGB_T foreground) {
    appBar_.setColorOverride(background, foreground);
    pageLabel_.setColor(foreground);
    app_.screen().invalidate();
  }

  /// \brief True if the Previous and Next buttons are shown (the default is off:
  /// swipe the text instead).
  bool buttonsVisible() const { return buttonsVisible_; }

  /// \brief Shows or hides the page number in the title bar.
  void setPageNumberVisible(bool visible) {
    pageNumberVisible_ = visible;
    updateTitle();  // the title may use the space of the page number
    updateVisibility();
  }

  /// \brief Shows or hides the title bar (with the menu): hidden, the text
  /// gets its space (e.g. an immersive reading mode). The shown page is
  /// fitted again.
  void setTitleBarVisible(bool visible) {
    if (visible == titleBarVisible_) return;
    titleBarVisible_ = visible;
    layout();
    if (!starts_.empty() && !coverShown_) {
      starts_.resize(current_ + 1);  // the pages after it are fitted again
      showPage(current_);
    }
    updateVisibility();
  }
  bool isTitleBarVisible() const { return titleBarVisible_; }

  /// \brief Called when the page text is tapped outside of links and images.
  /// The first tap of a double tap is reported here as well.
  std::function<void()> onTapPage;
  /// \brief Called when the page is double tapped outside of links and images,
  /// e.g. to switch an immersive mode. Unlike a single tap, it is not mixed up
  /// with a tap on a link: a double tap whose first tap followed a link is ignored.
  std::function<void()> onDoubleTapPage;

  /// \brief The starts of the pages known so far and the index of the shown
  /// one, e.g. to give them to a new reader for another screen size (see
  /// restorePages()).
  const std::vector<Position>& pageStarts() const { return starts_; }
  uint32_t pageIndex() const { return current_; }
  /// \brief The page number of pageStarts()[0].
  uint32_t firstPageNumber() const { return base_ + 1; }
  bool isCoverShown() const { return coverShown_; }

  /// \brief Shows page index of the page starts (from pageStarts() of a reader
  /// of the same book). Pages that were made for another size are fitted
  /// again when they are shown: nothing is left out or repeated.
  /// firstNumber is the page number of starts[0] (see firstPageNumber()).
  void restorePages(const std::vector<Position>& starts, uint32_t index, bool cover, uint32_t firstNumber = 1) {
    if (starts.empty() || index >= starts.size()) return;
    starts_ = starts;
    starts_.resize(index + 1);  // the pages after it are fitted again
    base_ = firstNumber >= 1 ? firstNumber - 1 : 0;
    history_.clear();
    coverShown_ = false;
    showPage(index);
    if (cover && cover_.has()) showCover();
  }

  /// \brief True if the page number is shown in the title bar (the default).
  bool isPageNumberVisible() const { return pageNumberVisible_; }

  /// \brief Shows or hides the Previous and Next buttons.
  void setButtonsVisible(bool visible) {
    buttonsVisible_ = visible;
    updateVisibility();
    layout();
    app_.screen().invalidate();
  }

  /// \brief Opens the settings screen (also available in the system menu).
  void showSettings() {
    darkSwitch_.setValue(dark_);
    buttonsSwitch_.setValue(buttonsVisible_);
    app_.screen().presentDialog(settings_);
  }

  /// \brief Saves screenshots of the cover (if any), the next text pages and the
  /// settings screen. The sketch opens the file: store(name, write) must create
  /// the image file "name", call write(out) with its Print, close the file and
  /// return the result of write().
  void saveScreenshots(const std::function<bool(const char* name, const std::function<bool(Print&)>& write)>& store,
                       uint32_t pages = 3) {
    auto shot = [this, &store](const char* name) {
      app_.screen().invalidate();
      app_.update();
      return store(name, [this](Print& out) { return app_.saveScreenshot(out); });
    };
    goTo(Position(0, 0));
    if (cover_.has()) {
      showCover();
      shot("cover");
    }
    for (uint32_t i = 0; i < pages && hasNext(); ++i) {
      next();
      shot(("page" + std::to_string(i + 1)).c_str());
    }
    showSettings();
    shot("settings");
    app_.screen().dismissDialog();
  }

  /// \brief The TinyMaterialDesign app, e.g. for app().saveScreenshot(file).
  tinymd::App<RGB_T>& app() { return app_; }

 private:
  static constexpr int32_t kMargin = 12;
  static constexpr int32_t kTextMargin = 6;  // around the page text
  static constexpr int32_t kTitleHeight = 56;
  static constexpr int32_t kNavHeight = 56;
  static constexpr int32_t kButtonWidth = 100;
  static constexpr int32_t kBadgeGap = 4;      // space between the page number and the menu icon
  static constexpr int32_t kRowHeight = 44;
  static constexpr size_t kMaxBookmarks = 32;

  // The sizes above are for the 240 x 320 screen. The layout scales them to the
  // screen: a smaller screen gets a smaller title bar, navigation bar, rows and
  // buttons, so the same code works from about 160 x 128 pixels up.
  int32_t titleHeight() const { return std::min<int32_t>(kTitleHeight, std::max<int32_t>(28, app_.height() / 5)); }
  int32_t navBarHeight() const { return std::min<int32_t>(kNavHeight, std::max<int32_t>(32, app_.height() / 5)); }
  int32_t rowHeight() const {
    return std::min<int32_t>(kRowHeight, std::max<int32_t>(24, (app_.height() - titleHeight()) / 6));
  }
  int32_t buttonWidth() const { return std::min<int32_t>(kButtonWidth, (app_.width() - 3 * kMargin) / 2); }

  static constexpr size_t kMaxHistory = 32;
  /// page starts kept in the history in all (8 bytes each): the oldest jumps
  /// are dropped to stay below it
  static constexpr size_t kMaxHistoryStarts = kMaxPages;

  /// \brief A bookmark: the start of a page and its label.
  struct Bookmark {
    ReadingPosition pos;  // with the pages before it: its number is kept
    std::string label;
  };
  /// page starts kept per bookmark and for the last page of a book (8 bytes
  /// each): the pages before them can be turned to with their numbers
  static constexpr size_t kPositionStarts = 64;
  /// books whose last page is remembered without loadPosition/storePosition
  static constexpr size_t kMaxRecentBooks = 8;

  /// \brief A link in the shown page text: the characters [begin, end) and the
  /// target that Doc::resolveLink() accepts.
  struct PageLink {
    size_t begin = 0;
    size_t end = 0;
    std::string target;
  };

  /// \brief A character range [begin, end) of the shown page text.
  struct Span {
    size_t begin = 0;
    size_t end = 0;
  };

  /// \brief An image marker in the page text: its position and PalmDB record.
  struct ImageSpan {
    size_t begin = 0;
    uint32_t record = 0;
  };

  /// \brief An image of the page: its marker position, record and decoded picture
  /// (null if it could not be decoded: the line is left empty).
  struct PageImage {
    size_t begin = 0;
    uint32_t record = 0;
    std::shared_ptr<tinygpu::Surface<RGB_T>> pic;
  };

  /// \brief The full-screen view of an image: black, the picture centred, a tap
  /// closes it.
  class ImageView : public tinymd::Widget<RGB_T> {
   public:
    std::function<void()> onClose;

    void setImage(std::shared_ptr<tinygpu::Surface<RGB_T>> pic) { pic_ = std::move(pic); }

    void draw(tinygpu::ISurface<RGB_T>& target) override {
      target.fillRect(static_cast<size_t>(this->bounds.x), static_cast<size_t>(this->bounds.y),
                      static_cast<size_t>(this->bounds.w), static_cast<size_t>(this->bounds.h), RGB_T(0, 0, 0));
      if (!pic_) return;
      const int32_t x = this->bounds.x + (this->bounds.w - static_cast<int32_t>(pic_->width())) / 2;
      const int32_t y = this->bounds.y + (this->bounds.h - static_cast<int32_t>(pic_->height())) / 2;
      target.drawSprite(static_cast<size_t>(x < 0 ? 0 : x), static_cast<size_t>(y < 0 ? 0 : y), *pic_);
    }

    bool onGesture(const tinygpu::GestureEvent& event) override {
      if (event.phase != tinygpu::GesturePhase::kEnded || event.type != tinygpu::GestureType::kTap) return false;
      if (onClose) onClose();
      return true;
    }

   private:
    std::shared_ptr<tinygpu::Surface<RGB_T>> pic_;
  };

  /// \brief The text of a page. Swipes turn pages; a tap on a link calls onLink
  /// with its target. Headings are drawn with the title font, on their own lines.
  /// The layout is computed in one place, so drawing, the tap mapping and the
  /// page height agree.
  class PageTextBlock : public tinymd::TextBlock<RGB_T> {
   public:
    /// \brief Called with true for a swipe to the left (next page) and false for a
    /// swipe to the right (previous page).
    std::function<void(bool)> onSwipe;
    /// \brief A tap that is not on a link or an image.
    std::function<void()> onTap;
    /// \brief A double tap that is not on a link or an image (and whose first
    /// tap did not follow a link or open an image).
    std::function<void()> onDoubleTap;
    /// \brief True if the first tap of a double tap followed a link or opened
    /// an image (anywhere: the taps may hit different widgets); clears it.
    std::function<bool()> takeFollowed;
    /// \brief The color of the links (see setDark()).
    RGB_T linkColor = linkColorFor(true);

    /// \brief A blue for links that reads well on the dark or the light theme.
    static RGB_T linkColorFor(bool dark) { return dark ? RGB_T(0x64, 0xB5, 0xF6) : RGB_T(0x15, 0x65, 0xC0); }
    /// \brief Called with the target of a tapped link.
    std::function<void(const std::string&)> onLink;
    /// \brief Called with the PalmDB record of a tapped image.
    std::function<void(uint32_t)> onImage;

    /// \brief Shows text (already without markers) with its links, headings and images.
    void setPage(const std::string& text, std::vector<PageLink> links, std::vector<Span> headings,
                 std::vector<PageImage> images) {
      images_ = std::move(images);
      // a page that is mostly links (a table of contents) gets more space between the
      // lines, so a tap is less likely to hit the neighbouring entry
      size_t linkChars = 0;
      for (const PageLink& l : links) linkChars += l.end - l.begin;
      spacing_ = (!text.empty() && linkChars * 2 > text.size()) ? kLinkSpacing : kSpacing;
      links_ = std::move(links);
      // sorted for isLink()
      std::sort(links_.begin(), links_.end(), [](const PageLink& a, const PageLink& b) { return a.begin < b.begin; });
      headings_ = std::move(headings);
      this->setText(text.c_str());
      linesValid_ = false;
    }

    /// \brief The number of characters of the page text (as set) in the lines
    /// that fit the height: the end of the last word of the last line that
    /// fits. 0 if no line with words fits.
    size_t fittingChars(int32_t width, int32_t height) const {
      const std::vector<Line>& all = lines(width);
      size_t end = 0;
      for (const Line& l : all) {
        if (l.y + l.height - this->bounds.y > height) break;
        if (!l.words.empty()) end = l.words.back().end;
      }
      return end;
    }

    /// \brief The height the page text needs at the given width.
    int32_t textHeight(int32_t width) const {
      const std::vector<Line>& all = lines(width);
      return all.empty() ? 0 : all.back().y + all.back().height - this->bounds.y;
    }


    void draw(tinygpu::ISurface<RGB_T>& target) override {
      const tinymd::MaterialTheme<RGB_T>& t = this->theme();
      const RGB_T background = t.colors.background;
      for (const Line& l : lines(this->bounds.w)) {
        if (l.pic != nullptr) {
          const int32_t x = this->bounds.x + (this->bounds.w - static_cast<int32_t>(l.pic->width())) / 2;
          target.drawSprite(static_cast<size_t>(x < 0 ? 0 : x), static_cast<size_t>(l.y), *l.pic);
          continue;
        }
        if (l.text.empty()) continue;
        const RGB_T color = l.heading ? t.colors.onSurface : t.colors.onSurfaceVariant;
        if (l.runs.empty()) {
          l.font->drawText(target, static_cast<int16_t>(this->bounds.x), static_cast<int16_t>(l.y), l.text.c_str(),
                           color, background, false);
          continue;
        }
        // a line with links: its runs (laid out in layoutLines()), the links in blue
        for (const Run& r : l.runs) {
          l.font->drawText(target, static_cast<int16_t>(this->bounds.x + r.x), static_cast<int16_t>(l.y),
                           r.text.c_str(), r.link ? linkColor : color, background, false);
        }
      }
    }

    bool onGesture(const tinygpu::GestureEvent& event) override {
      if (event.phase != tinygpu::GesturePhase::kEnded) return false;
      if (event.type == tinygpu::GestureType::kDoubleTap) {
        // the second tap after following a link (e.g. on the page the link
        // showed) is neither a double tap nor a tap
        if (takeFollowed && takeFollowed()) return true;
        // a quick tap on a link or an image after another tap: a tap
        std::string target;
        if (onLink && linkAt(event.point.x, event.point.y, target)) {
          onLink(target);
          return true;
        }
        uint32_t record = 0;
        if (onImage && imageAt(event.point.x, event.point.y, record)) {
          onImage(record);
          return true;
        }
        if (onDoubleTap) onDoubleTap();
        return true;
      }
      if (event.type == tinygpu::GestureType::kTap) {
        std::string target;
        if (onLink && linkAt(event.point.x, event.point.y, target)) {
          onLink(target);
          return true;
        }
        uint32_t record = 0;
        if (onImage && imageAt(event.point.x, event.point.y, record)) {
          onImage(record);
          return true;
        }
        if (onTap) {
          onTap();
          return true;
        }
        return false;
      }
      if (event.type == tinygpu::GestureType::kSwipeLeft) {
        if (onSwipe) onSwipe(true);
        return true;
      }
      if (event.type == tinygpu::GestureType::kSwipeRight) {
        if (onSwipe) onSwipe(false);
        return true;
      }
      return false;
    }

   private:
    /// Line spacing (the same as tinymd::TextBlock's default).
    static constexpr int32_t kSpacing = 3;
    /// Line spacing on pages that are mostly links.
    static constexpr int32_t kLinkSpacing = 12;
    int32_t spacing_ = kSpacing;  // the spacing of the page shown

    struct Word {
      size_t begin;    // index in the text
      size_t end;
      size_t linePos;  // index in the line it is drawn in
    };

    /// A part of a line that is all link or all text (see layoutRuns()).
    struct Run {
      std::string text;
      int32_t x = 0;  // offset from the left of the text area
      bool link = false;
    };

    struct Line {
      std::vector<Run> runs;     // only for a line with links
      std::string text;          // the words joined by single spaces
      std::vector<Word> words;
      tinygpu::IFont<RGB_T>* font = nullptr;
      bool heading = false;
      const tinygpu::Surface<RGB_T>* pic = nullptr;  // an image line
      uint32_t record = 0;
      int32_t y = 0;             // top of the line
      int32_t height = 0;        // font height (or picture height) plus spacing
    };

    /// \brief The lines of the page at the width: laid out once per text,
    /// width, position and fonts (the page is fitted, drawn and hit tested).
    const std::vector<Line>& lines(int32_t width) const {
      const auto& theme = this->theme();
      const void* body = tinymd::fontForTypographyRole(tinymd::TypographyRole::kBody, theme);
      const void* title = tinymd::fontForTypographyRole(tinymd::TypographyRole::kTitle, theme);
      if (!linesValid_ || linesWidth_ != width || linesY_ != this->bounds.y || linesBody_ != body ||
          linesTitle_ != title) {
        layoutLines(width, lines_);
        linesValid_ = true;
        linesWidth_ = width;
        linesY_ = this->bounds.y;
        linesBody_ = body;
        linesTitle_ = title;
      }
      return lines_;
    }

    /// The marker character of an image in the page text (see TinyMobi.h).
    static constexpr char kImageMarker = '\x06';
    /// Line widths this close to the width are measured as a whole.
    static constexpr int32_t kFitTolerance = 3;

    /// An image line: the picture of the image at position ps (blank if it has none).
    void imageLine(size_t ps, tinygpu::IFont<RGB_T>* font, std::vector<Line>& out) const {
      Line line;
      line.font = font;
      for (const PageImage& im : images_) {
        if (im.begin == ps && im.pic) {
          line.pic = im.pic.get();
          line.record = im.record;
          break;
        }
      }
      out.push_back(line);
    }

    bool isHeading(size_t index) const {
      for (const Span& h : headings_) {
        if (index >= h.begin && index < h.end) return true;
      }
      return false;
    }

    /// \brief Splits the text into paragraphs (at newlines) and wraps each one.
    void layoutLines(int32_t width, std::vector<Line>& out) const {
      out.clear();
      const std::string& text = this->text();
      const auto& theme = this->theme();
      tinygpu::IFont<RGB_T>* body = tinymd::fontForTypographyRole(tinymd::TypographyRole::kBody, theme);
      tinygpu::IFont<RGB_T>* title = tinymd::fontForTypographyRole(tinymd::TypographyRole::kTitle, theme);
      size_t ps = 0;
      for (;;) {
        size_t pe = text.find('\n', ps);
        if (pe == std::string::npos) pe = text.size();
        if (ps == pe && pe == text.size() && !text.empty()) break;  // no blank line after the last newline
        if (pe == ps + 1 && text[ps] == kImageMarker) {
          imageLine(ps, body, out);
        } else {
          const bool heading = isHeading(ps);
          wrapParagraph(text, ps, pe, width, heading ? title : body, heading, out);
        }
        if (pe >= text.size()) break;
        ps = pe + 1;
      }
      int32_t y = this->bounds.y;
      for (Line& l : out) {
        if (!links_.empty() && l.pic == nullptr && !l.text.empty()) layoutRuns(l);
        l.y = y;
        l.height = (l.pic != nullptr ? static_cast<int32_t>(l.pic->height())
                                     : static_cast<int32_t>(l.font->getHeight(1))) + spacing_;
        y += l.height;
      }
    }

    void wrapParagraph(const std::string& text, size_t ps, size_t pe, int32_t width, tinygpu::IFont<RGB_T>* font,
                       bool heading, std::vector<Line>& out) const {
      const size_t before = out.size();
      Line line;
      line.font = font;
      line.heading = heading;
      // each word is measured once: the width of a line is the sum of its words
      // and spaces; only a sum close to the width is checked on the whole line
      // (kerning, rounding)
      auto measure = [&](const std::string& s) { return static_cast<int32_t>(font->measureTextWidth(s.c_str())); };
      // a font may add spacing between characters, which the widths of the
      // single words leave out: joining two words with a space adds the
      // space and joinW (the spacing on both sides of the space)
      const int32_t spaceW = measure(" ");
      const int32_t letterW = measure("n");
      int32_t joinW = measure("n n") - 2 * letterW - spaceW;
      if (joinW < 0) joinW = 0;
      const int32_t gapW = spaceW + joinW;
      int32_t lineW = 0;
      std::string word, candidate;
      auto fits = [&](int32_t sum) {
        if (sum <= width - kFitTolerance) return true;
        if (sum > width + kFitTolerance) return false;
        candidate = line.text;
        candidate += ' ';
        candidate += word;
        return measure(candidate) <= width;
      };
      auto endLine = [&]() {
        out.push_back(line);
        line = Line();
        line.font = font;
        line.heading = heading;
      };
      size_t wb = std::string::npos;
      for (size_t i = ps; i <= pe; ++i) {
        const char c = i < pe ? text[i] : ' ';
        if (c != ' ') {
          if (wb == std::string::npos) wb = i;
          continue;
        }
        if (wb == std::string::npos) continue;
        word.assign(text, wb, i - wb);
        const int32_t wordW = measure(word);
        if (!line.text.empty() && !fits(lineW + gapW + wordW)) {
          endLine();
          line.text = word;
          line.words.push_back(Word{wb, i, 0});
          lineW = wordW;
        } else {
          line.words.push_back(Word{wb, i, line.text.empty() ? 0 : line.text.size() + 1});
          if (!line.text.empty()) {
            line.text += ' ';
            lineW += gapW;
          }
          line.text += word;
          lineW += wordW;
        }
        wb = std::string::npos;
      }
      if (!line.text.empty()) endLine();
      if (out.size() == before) endLine();  // an empty paragraph is a blank line
    }

    /// \brief Finds the image under the point (x, y), if any.
    bool imageAt(int32_t x, int32_t y, uint32_t& record) const {
      if (images_.empty()) return false;
      for (const Line& l : lines(this->bounds.w)) {
        const int32_t top = l.y - spacing_ / 2;
        const int32_t bottom = l.y + l.height - spacing_ / 2;
        if (y < top || y >= bottom) continue;
        if (l.pic == nullptr) return false;
        record = l.record;
        return x >= this->bounds.x && x < this->bounds.x + this->bounds.w;
      }
      return false;
    }

    /// \brief Finds the link under the point (x, y), if any.
    bool linkAt(int32_t x, int32_t y, std::string& target) const {
      if (links_.empty()) return false;
      const std::string& text = this->text();
      for (const Line& l : lines(this->bounds.w)) {
        // the space between two lines is shared: each line takes half of it on either side
        const int32_t top = l.y - spacing_ / 2;
        const int32_t bottom = l.y + l.height - spacing_ / 2;
        if (y < top || y >= bottom) continue;
        for (const Word& w : l.words) {
          const std::string word = text.substr(w.begin, w.end - w.begin);
          const int32_t x0 = this->bounds.x + static_cast<int32_t>(l.font->measureTextWidth(l.text.substr(0, w.linePos).c_str()));
          const int32_t x1 = x0 + static_cast<int32_t>(l.font->measureTextWidth(word.c_str()));
          if (x < x0 || x >= x1) continue;
          for (const PageLink& k : links_) {
            if (w.begin >= k.begin && w.begin < k.end) {
              target = k.target;
              return true;
            }
          }
          return false;
        }
        return false;
      }
      return false;
    }

    /// \brief True if the word is part of a link (as for a tap, see linkAt()).
    /// links_ is sorted by begin (see setPage()): a binary search.
    bool isLink(const Word& w) const {
      auto it = std::upper_bound(links_.begin(), links_.end(), w.begin,
                                 [](size_t pos, const PageLink& k) { return pos < k.begin; });
      if (it == links_.begin()) return false;
      --it;
      return w.begin < it->end;
    }

    /// \brief The runs of a line with links: words that are all links or all
    /// text, each with its text and x offset. None if the line has no link.
    void layoutRuns(Line& l) const {
      l.runs.clear();
      bool anyLink = false;
      for (const Word& w : l.words) anyLink = anyLink || isLink(w);
      if (!anyLink) return;
      size_t run = 0;  // the first word of the run
      while (run < l.words.size()) {
        const bool link = isLink(l.words[run]);
        size_t last = run;
        while (last + 1 < l.words.size() && isLink(l.words[last + 1]) == link) ++last;
        const size_t from = l.words[run].linePos;
        const size_t to = l.words[last].linePos + (l.words[last].end - l.words[last].begin);
        Run r;
        r.text = l.text.substr(from, to - from);
        r.x = static_cast<int32_t>(l.font->measureTextWidth(l.text.substr(0, from).c_str()));
        r.link = link;
        l.runs.push_back(std::move(r));
        run = last + 1;
      }
    }

    std::vector<PageLink> links_;
    std::vector<Span> headings_;
    std::vector<PageImage> images_;
    // the layout of lines() (see there)
    mutable std::vector<Line> lines_;
    mutable bool linesValid_ = false;
    mutable int32_t linesWidth_ = 0, linesY_ = 0;
    mutable const void* linesBody_ = nullptr;
    mutable const void* linesTitle_ = nullptr;
  };

  /// \brief The place of the page number: left of the menu icon, in the title bar.
  /// The page number is right-aligned: its box ends just left of the menu icon, and
  /// is as wide as the number (see updateTitle()).
  tinymd::Bounds pageLabelBounds(int32_t textWidth) const {
    const tinymd::Bounds menu = appBar_.trailingRect();
    return tinymd::Bounds(menu.x - kBadgeGap - textWidth, appBar_.bounds.y, textWidth, titleHeight());
  }

  /// \brief True if the page number is shown (the setting, and a book is open).
  bool pageNumberShown() const { return pageNumberVisible_ && doc_.isOpen(); }

  /// \brief The title bar with the book title, the page number and the menu icon.
  void buildTitleBar() {
    appBar_ = tinymd::AppBar<RGB_T>(tinymd::Bounds(0, 0, app_.width(), titleHeight()), "");
    menuButton_ = tinymd::IconButton<RGB_T>(appBar_.trailingRect(), tinymd::drawMenu<RGB_T>);
    menuButton_.onClick = [this]() {
      closeFileDialog();
      openMenu();
    };
    appBar_.trailing = &menuButton_;
    app_.screen().addFixedWidget(appBar_);
    // the page number, left of the menu icon (the title is cut before it)
    pageLabel_ = tinymd::Label<RGB_T>(pageLabelBounds(0), "", tinymd::TypographyRole::kTitle);
    app_.screen().addFixedWidget(pageLabel_);
    updateTitle();
  }

  /// \brief The system menu.
  void buildMenu() {
    const int32_t w = app_.width();
    const int32_t h = app_.height();
    const int32_t menuW = std::min<int32_t>(170, w - 8);
    const int32_t itemH = std::min<int32_t>(32, std::max<int32_t>(20, (h - titleHeight()) / 7));
    menu_ = tinymd::Menu<RGB_T>(tinymd::Bounds(w - menuW - 4, titleHeight(), menuW, 7 * itemH));

    openItem_ = tinymd::ListItem<RGB_T>(menu_.itemRect(0, itemH), "Open book");
    openItem_.onClick = [this]() {
      app_.screen().dismissDialog();
      openFileDialog();
    };
    menu_.addItem(openItem_);

    startItem_ = tinymd::ListItem<RGB_T>(menu_.itemRect(1, itemH), "Go to start");
    startItem_.onClick = [this]() {
      app_.screen().dismissDialog();
      goTo(Position(0, 0));
      if (cover_.has()) showCover();
    };
    menu_.addItem(startItem_);

    bookmarksItem_ = tinymd::ListItem<RGB_T>(menu_.itemRect(2, itemH), "Bookmarks");
    bookmarksItem_.onClick = [this]() {
      app_.screen().dismissDialog();
      openBookmarks();
    };
    menu_.addItem(bookmarksItem_);

    settingsItem_ = tinymd::ListItem<RGB_T>(menu_.itemRect(3, itemH), "Settings");
    settingsItem_.onClick = [this]() {
      app_.screen().dismissDialog();
      showSettings();
    };
    menu_.addItem(settingsItem_);

    aboutItem_ = tinymd::ListItem<RGB_T>(menu_.itemRect(4, itemH), "About");
    aboutItem_.onClick = [this]() {
      app_.screen().dismissDialog();
      openAbout();
    };
    menu_.addItem(aboutItem_);

    closeItem_ = tinymd::ListItem<RGB_T>(menu_.itemRect(5, itemH), "Close");
    closeItem_.onClick = [this]() {
      app_.screen().dismissDialog();
      closeRequested_ = true;  // see update(): onClose may delete the reader
    };
    menu_.addItem(closeItem_);
    menu_.onOutsideTap = [this]() { app_.screen().dismissDialog(); };
  }

  /// \brief The About dialog with the author, publisher and language of the book.
  void openAbout() {
    const int32_t w = app_.width();
    const int32_t h = app_.height();
    const int32_t dialogH = std::min<int32_t>(200, h - 16);
    // the page that is shown now (the dialog copies the text)
    const std::string page = coverShown_ ? std::string("Cover") : std::to_string(pageNumber());
    const std::string text = aboutText_ + "\nPage: " + page;
    about_ = tinymd::Dialog<RGB_T>(tinymd::Bounds(16, (h - dialogH) / 2, w - 32, dialogH), bookTitle_.c_str(),
                                   text.c_str());
    aboutOk_ = tinymd::Button<RGB_T>(about_.actionRect(0, 1), "OK");
    aboutOk_.onClick = [this]() { app_.screen().dismissDialog(); };
    about_.addAction(aboutOk_);
    app_.screen().presentDialog(about_);
  }

  /// \brief The settings screen: a panel with the dark mode and the navigation
  /// button switches, and a Done button.
  void buildSettings() {
    const int32_t w = app_.width();
    const int32_t h = app_.height();
    const int32_t panelH = std::min<int32_t>(300, h - 16);
    // the rows are placed for a 300 pixel panel and scaled to the panel height
    auto row = [panelH](int32_t y) { return y * panelH / 300; };
    // narrow screens: a smaller margin, switches and label column, so the labels fit
    const bool narrow = w < 200;
    const int32_t pad = narrow ? 4 : 12;
    const int32_t switchW = narrow ? 44 : 52, switchH = narrow ? 26 : 32;
    const tinymd::Bounds panel(pad, (h - panelH) / 2, w - 2 * pad, panelH);
    settings_ = tinymd::Container<RGB_T>(panel);
    settingsBackground_ = tinymd::Card<RGB_T>(panel);
    settings_.addChild(settingsBackground_);

    const int32_t rowX = panel.x + (narrow ? 8 : 16);
    const int32_t labelW = panel.w - (narrow ? 16 : 32) - switchW - 8;
    settingsTitle_ = tinymd::Label<RGB_T>(tinymd::Bounds(rowX, panel.y + row(12), panel.w - 32, 32), "Settings",
                                          tinymd::TypographyRole::kTitle);
    darkLabel_ = tinymd::Label<RGB_T>(tinymd::Bounds(rowX, panel.y + row(60), labelW, 32), "Dark mode");
    darkSwitch_ = tinymd::Switch<RGB_T>(tinymd::Bounds(rowX + labelW + 8, panel.y + row(60), switchW, switchH), dark_);
    darkSwitch_.onChange = [this](bool on) { setDark(on); };
    buttonsLabel_ =
        tinymd::Label<RGB_T>(tinymd::Bounds(rowX, panel.y + row(112), labelW, 32), "Navigation buttons");
    buttonsSwitch_ =
        tinymd::Switch<RGB_T>(tinymd::Bounds(rowX + labelW + 8, panel.y + row(112), switchW, switchH), buttonsVisible_);
    buttonsSwitch_.onChange = [this](bool on) { setButtonsVisible(on); };
    pageNumberRowLabel_ =
        tinymd::Label<RGB_T>(tinymd::Bounds(rowX, panel.y + row(164), labelW, 32), "Page number");
    pageNumberSwitch_ =
        tinymd::Switch<RGB_T>(tinymd::Bounds(rowX + labelW + 8, panel.y + row(164), switchW, switchH), pageNumberVisible_);
    pageNumberSwitch_.onChange = [this](bool on) { setPageNumberVisible(on); };
    // the hint stays above the Done button (see below)
    const int32_t hintY = std::min<int32_t>(panel.y + row(208), panel.bottom() - (narrow ? 8 : 12) - (narrow ? 32 : 40) - 28);
    settingsHint_ = tinymd::Label<RGB_T>(tinymd::Bounds(rowX, hintY, panel.w - 32, 24),
                                         "Swipe the text to turn pages.",
                                         tinymd::TypographyRole::kLabel);
    // on a very short panel the hint would cover the last row: it is left out
    settingsHint_.visible = hintY >= panel.y + row(164) + 40;
    // the Done button sits in the bottom right corner of the panel, and the hint
    // above it ends before the button
    const int32_t doneW = std::min<int32_t>(100, panel.w / 2), doneH = narrow ? 32 : 40;
    const int32_t doneX = panel.right() - (narrow ? 8 : 16) - doneW;
    const int32_t doneY = panel.bottom() - (narrow ? 8 : 12) - doneH;
    settingsDone_ = tinymd::Button<RGB_T>(tinymd::Bounds(doneX, doneY, doneW, doneH), "Done", tinymd::ButtonVariant::kText);
    settingsDone_.onClick = [this]() { app_.screen().dismissDialog(); };

    settings_.addChild(settingsTitle_);
    settings_.addChild(darkLabel_);
    settings_.addChild(darkSwitch_);
    settings_.addChild(buttonsLabel_);
    settings_.addChild(buttonsSwitch_);
    settings_.addChild(pageNumberRowLabel_);
    settings_.addChild(pageNumberSwitch_);
    settings_.addChild(settingsHint_);
    settings_.addChild(settingsDone_);
  }

  /// \brief The bookmarks panel: a row to bookmark the shown page, and one row per
  /// bookmark. The bookmarks are kept for this session.
  void openBookmarks() {
    const int32_t w = app_.width();
    const int32_t h = app_.height();
    const tinymd::Bounds panel(8, titleHeight() + 4, w - 16, h - titleHeight() - 12);
    const tinymd::Bounds row0(panel.x + 8, panel.y + 8, panel.w - 16, rowHeight());
    bookmarkRows_.clear();
    bookmarksPanel_ = tinymd::Container<RGB_T>(panel);
    bookmarksBackground_ = tinymd::Card<RGB_T>(panel);
    bookmarksPanel_.setTheme(dialogTheme());
    bookmarksPanel_.addChild(bookmarksBackground_);

    auto addRow = [this](const tinymd::Bounds& rect, const std::string& label, std::function<void()> onClick) {
      std::unique_ptr<tinymd::ListItem<RGB_T>> row(new tinymd::ListItem<RGB_T>(rect, label.c_str()));
      row->onClick = std::move(onClick);
      bookmarksPanel_.addChild(*row);
      bookmarkRows_.push_back(std::move(row));
    };

    addRow(row0, "Close", [this]() { app_.screen().dismissDialog(); });
    int32_t y = row0.y + rowHeight() + 4;
    addRow(tinymd::Bounds(row0.x, y, row0.w, rowHeight()), "Add bookmark - page " + std::to_string(pageNumber()),
           [this]() {
             app_.screen().dismissDialog();
             if (bookmarks_.size() >= kMaxBookmarks) return;
             Bookmark b;
             b.pos = readingPosition();
             b.label = coverShown_ ? std::string("Cover") : "Page " + std::to_string(pageNumber());
             bookmarks_.push_back(b);
           });
    y += rowHeight() + 4;
    for (size_t i = 0; i < bookmarks_.size(); ++i) {
      addRow(tinymd::Bounds(row0.x, y, row0.w, rowHeight()), bookmarks_[i].label, [this, i]() {
        app_.screen().dismissDialog();
        showPosition(bookmarks_[i].pos);
      });
      y += rowHeight();
    }
    app_.screen().presentDialog(bookmarksPanel_);
  }

  /// \brief Opens the system menu; "Close" is only listed if onClose is set.
  void openMenu() {
    closeItem_.visible = static_cast<bool>(onClose);
    // all six slots are kept, so a hidden "Close" does not leave a scroll bar
    menu_.bounds.h = 6 * startItem_.bounds.h;
    app_.screen().presentDialog(menu_);
  }

  /// \brief Shows the (shortened) book title and the page number in the title bar.
  void updateTitle() {
    if (!doc_.isOpen()) {  // no book: the application name, and no page number
      appBar_.setTitle("TinyMOBI");
      pageLabel_.setText("");
      return;
    }
    tinygpu::IFont<RGB_T>& font = *(dark_ ? darkTheme_ : lightTheme_).typography.title;
    auto width = [&](const std::string& t) { return static_cast<int32_t>(font.measureTextWidth(t.c_str())); };
    // the page number, right-aligned next to the menu icon
    const std::string number = std::to_string(pageNumber());
    pageLabel_.setText(number.c_str());
    pageLabel_.bounds = pageLabelBounds(width(number));
    // the title is cut to the width between its start and the page number (or the menu)
    const int32_t start = appBar_.bounds.x + 16;
    const int32_t end = (pageNumberShown() ? pageLabel_.bounds.x : menuButton_.bounds.x) - kBadgeGap;
    const int32_t avail = end - start;
    std::string shortTitle = bookTitle_;
    if (width(shortTitle) > avail) {
      while (!shortTitle.empty() && width(shortTitle + "...") > avail) shortTitle.pop_back();
      shortTitle += "...";
    }
    appBar_.setTitle(shortTitle.c_str());
  }

  /// \brief The title bar at the top, the text area and, if enabled, the navigation
  /// buttons at the bottom.
  void layout() {
    const int32_t w = app_.width();
    const int32_t h = app_.height();
    appBar_.bounds = tinymd::Bounds(0, 0, w, titleHeight());
    menuButton_.bounds = appBar_.trailingRect();
    text_.bounds = textBounds();
    // above the navigation buttons: a tap on a disabled button does nothing
    const int32_t top = titleBarVisible_ ? titleHeight() : 0;
    swipeArea_.bounds = tinymd::Bounds(0, top, w, h - top - navHeight());
    pageLabel_.bounds = pageLabelBounds(pageLabel_.bounds.w);
    const int32_t buttonY = h - navBarHeight() + 8;
    prev_.bounds = tinymd::Bounds(kMargin, buttonY, buttonWidth(), 40);
    next_.bounds = tinymd::Bounds(w - kMargin - buttonWidth(), buttonY, buttonWidth(), 40);
  }

  /// \brief The area for the text of the shown page: below the title bar, and
  /// below the cover on the first page. The bottom is above the navigation
  /// buttons when they are shown.
  tinymd::Bounds textBounds() const {
    const int32_t w = app_.width();
    const int32_t h = app_.height();
    const int32_t top = (titleBarVisible_ ? titleHeight() : 0) + kTextMargin;
    const int32_t bottom = h - navHeight() - kTextMargin;
    return tinymd::Bounds(kTextMargin, top, w - 2 * kTextMargin, bottom - top);
  }

  /// \brief The height of the navigation buttons at the bottom (0 if they are hidden).
  int32_t navHeight() const { return buttonsVisible_ ? navBarHeight() : 0; }


  /// \brief Shows the cover page or the text page, with the bars that belong to it.
  void updateVisibility() {
    const bool cover = coverShown_ && cover_.has();
    cover_.view.visible = cover;
    text_.visible = !cover;
    swipeArea_.visible = !cover;
    appBar_.visible = !cover && titleBarVisible_;
    menuButton_.visible = !cover && titleBarVisible_;
    pageLabel_.visible = !cover && titleBarVisible_ && pageNumberShown();
    prev_.visible = buttonsVisible_ && !cover;
    next_.visible = buttonsVisible_ && !cover;
    app_.screen().invalidate();
  }

  /// \brief Shows a page whose start is starts_[index] (known).
  void showPage(uint32_t index) {
    current_ = index;
    text_.bounds = textBounds();
    std::string text;
    bool eof = readCandidate(starts_[index], text);
    bool cut = false;
    if (!eof) cut = cutAtWord(text) || cut;
    cut = fitText(text) || cut;
    // the page ends where its text ends
    Position end = endOf(text.size());
    if (index + 1 < starts_.size() && end != starts_[index + 1]) {
      // the next page was made for another size (see restorePages())
      const Position next = starts_[index + 1];
      bool kept = false;
      if (before(next, end)) {
        // more fits now: end where the next page starts (nothing twice)
        for (size_t n = 0; n < candidateEnds_.size() && n <= text.size(); ++n) {
          if (candidateEnds_[n] == next) {
            text.resize(n);
            end = next;
            kept = true;
            break;
          }
        }
      } else if (starts_.size() < kMaxPages) {
        starts_.insert(starts_.begin() + index + 1, end);  // less fits: a page in between
        kept = true;
      }
      // otherwise the later starts do not match this page: they are dropped
      // and the next page starts at end (below), so nothing is left out or repeated
      if (!kept) starts_.resize(index + 1);
    }
    if (index + 1 == starts_.size() && (!eof || cut) && starts_.size() < kMaxPages) {
      starts_.push_back(end);
    }
    setText(text);
    updateTitle();
    prev_.enabled = hasPrevious();
    next_.enabled = hasNext();
    updateVisibility();
    rememberPosition();
  }

  /// \brief Reads up to kPageBytes of text from start. Returns true if the end of
  /// the book was reached.
  bool readCandidate(Position start, std::string& text) {
    text.clear();
    // the position after each byte: the end of the page without a second
    // seek (a seek decodes the text from the start of its record or part)
    candidateEnds_.clear();
    candidateEnds_.push_back(start);
    if (doc_.seek(start) != Error::None) return true;
    uint8_t b = 0;
    while (text.size() < kPageBytes) {
      if (doc_.read(&b, 1) == 0) return true;
      text.push_back(static_cast<char>(b));
      candidateEnds_.push_back(doc_.position());
    }
    return doc_.read(&b, 1) == 0;  // true if nothing follows
  }

  /// \brief True if a is before b in the text.
  static bool before(const Position& a, const Position& b) {
    return a.section < b.section || (a.section == b.section && a.offset < b.offset);
  }

  /// \brief Position after the first n bytes of the text read by readCandidate().
  Position endOf(size_t n) const {
    if (candidateEnds_.empty()) return Position(0, 0);
    return candidateEnds_[n < candidateEnds_.size() ? n : candidateEnds_.size() - 1];
  }

  /// \brief Cuts the text after its last word. Returns true if something was cut.
  static bool cutAtWord(std::string& text) {
    size_t sp = text.find_last_of(" \n\t\r");
    if (sp == std::string::npos || sp == 0) return false;
    text.resize(sp);
    return true;
  }

  /// \brief Removes the link markers from text (see TextMode::PlainLinks) and
  /// returns the links with their character positions in the result.
  /// \brief Splits the page text into the visible text, its links and headings. The
  /// newlines at the top of the page are dropped (no empty line before the first
  /// heading), and a first heading equal to hiddenHeading (the book title, shown in
  /// the title bar) is removed.
  static void stripLinks(const std::string& text, std::string& out, std::vector<PageLink>& links,
                         std::vector<Span>& headings, std::vector<ImageSpan>& images,
                         const std::string& hiddenHeading, std::vector<uint32_t>* rawIndex = nullptr) {
    out.clear();
    // rawIndex: the index in text of each character of out (and of the end)
    if (rawIndex != nullptr) rawIndex->clear();
    uint32_t pos = 0;
    links.clear();
    headings.clear();
    images.clear();
    PageLink cur;
    size_t headBegin = 0;
    bool inHead = false, inTarget = false, inLink = false;
    bool inImage = false;
    uint32_t imageRecord = 0;
    for (size_t at = 0; at < text.size(); ++at) {
      const char ch = text[at];
      pos = static_cast<uint32_t>(at);
      const uint8_t b = static_cast<uint8_t>(ch);
      if (b == kHeadBegin) {
        headBegin = out.size();
        inHead = true;
      } else if (b == kHeadEnd) {
        if (inHead && out.size() > headBegin) headings.push_back(Span{headBegin, out.size()});
        inHead = false;
      } else if (b == kImageBegin) {
        inImage = true;
        imageRecord = 0;
      } else if (inImage) {
        if (b == kImageEnd) {
          inImage = false;
          images.push_back(ImageSpan{out.size(), imageRecord});
          out.push_back('\x06');  // the image placeholder (PageTextBlock draws the picture)
          if (rawIndex != nullptr) rawIndex->push_back(pos);
        } else if (b >= '0' && b <= '9') {
          imageRecord = imageRecord * 10 + (b - '0');
        }
      } else if (b == kLinkBegin) {
        cur = PageLink();
        cur.begin = out.size();
        cur.target.clear();
        inTarget = inLink = true;
      } else if (inTarget) {
        if (b == kLinkTarget) inTarget = false;
        else cur.target.push_back(ch);
      } else if (b == kLinkEnd) {
        if (inLink && cur.end > cur.begin) links.push_back(cur);
        inLink = false;
      } else {
        if (b == '\n' && out.empty()) continue;  // no empty line at the top of the page
        out.push_back(ch);
        if (rawIndex != nullptr) rawIndex->push_back(pos);
        if (inLink) cur.end = out.size();
      }
    }
    // a link or heading cut by the end of the page: keep its visible part
    if (inLink && !inTarget && cur.end > cur.begin) links.push_back(cur);
    if (inHead && out.size() > headBegin) headings.push_back(Span{headBegin, out.size()});
    if (rawIndex != nullptr) rawIndex->push_back(static_cast<uint32_t>(text.size()));

    // a first heading that is the book title is not shown again (the title bar has it)
    if (!headings.empty() && headings[0].begin == 0 && !hiddenHeading.empty() &&
        trimmed(out.substr(0, headings[0].end)) == trimmed(hiddenHeading)) {
      size_t cut = headings[0].end;
      while (cut < out.size() && out[cut] == '\n') ++cut;
      out.erase(0, cut);
      if (rawIndex != nullptr) rawIndex->erase(rawIndex->begin(), rawIndex->begin() + static_cast<std::ptrdiff_t>(cut));
      headings.erase(headings.begin());
      for (Span& h : headings) {
        h.begin -= cut;
        h.end -= cut;
      }
      std::vector<PageLink> kept;
      for (PageLink& l : links) {
        if (l.begin < cut) continue;
        l.begin -= cut;
        l.end -= cut;
        kept.push_back(l);
      }
      links.swap(kept);
      std::vector<ImageSpan> keptImages;
      for (ImageSpan& im : images) {
        if (im.begin < cut) continue;
        im.begin -= cut;
        keptImages.push_back(im);
      }
      images.swap(keptImages);
    }
  }

  static std::string trimmed(const std::string& t) {
    const size_t b = t.find_first_not_of(" \n\t\r");
    if (b == std::string::npos) return std::string();
    const size_t e = t.find_last_not_of(" \n\t\r");
    return t.substr(b, e - b + 1);
  }

  /// \brief Cuts whole words until the text fits the text area. Returns true if
  /// something was cut. The text is measured without its link markers.
  bool fitText(std::string& text) {
    setText(text);  // the text block gets the headings and images too: its height depends on them
    if (text.size() < 2 || fitsPage()) return false;
    // one layout: the page ends after the last word of the last line that fits
    // (the lines before a cut are laid out the same way without the rest)
    const size_t shownEnd = text_.fittingChars(text_.bounds.w, text_.bounds.h);
    if (shownEnd > 0 && shownEnd < rawIndex_.size()) {
      const size_t cut = rawIndex_[shownEnd];
      if (cut >= 1 && cut + 1 < text.size()) {
        const char c = text[cut];
        if (c == ' ' || c == '\n' || c == '\t' || c == '\r') {
          const std::string before = text;
          setText(text.substr(0, cut));
          if (fitsPage()) {
            text.resize(cut);
            return true;
          }
          setText(before);  // not as expected: search below
        }
      }
    }
    // the places where the text can be cut (before a space, not at the ends)
    std::vector<size_t> cuts;
    for (size_t i = 1; i + 1 < text.size(); ++i) {
      const char c = text[i];
      if (c == ' ' || c == '\n' || c == '\t' || c == '\r') cuts.push_back(i);
    }
    if (cuts.empty()) return false;
    // binary search for the longest text that fits (the height grows with the
    // text): a few layouts instead of one per word
    const std::string full = text;
    size_t lo = 0, hi = cuts.size();
    size_t best = 0;  // nothing fits: the first word(s) anyway
    while (lo < hi) {
      const size_t mid = lo + (hi - lo) / 2;
      setText(full.substr(0, cuts[mid]));
      if (fitsPage()) {
        best = mid;
        lo = mid + 1;
      } else {
        hi = mid;
      }
    }
    text = full.substr(0, cuts[best]);
    setText(text);
    return true;
  }

  /// \brief True if the text that was set fits the text area.
  bool fitsPage() { return text_.textHeight(text_.bounds.w) <= text_.bounds.h; }

  /// \brief Shows the page text (raw, with markers): the links, headings and images
  /// are set, and each image is decoded to fit the text area.
  void setText(const std::string& raw) {
    std::string shown;
    std::vector<PageLink> links;
    std::vector<Span> headings;
    std::vector<ImageSpan> spans;
    stripLinks(raw, shown, links, headings, spans, bookTitle_, &rawIndex_);
    std::vector<PageImage> images;
    for (const ImageSpan& span : spans) {
      images.push_back(PageImage{span.begin, span.record,
                                 imageFor(span.record, text_.bounds.w, text_.bounds.h)});
    }
    text_.setPage(shown, std::move(links), std::move(headings), std::move(images));
  }

  /// \brief The decoded picture of an image record, fitted to maxW x maxH. The last
  /// few results are kept, so turning back to a page does not decode again.
  std::shared_ptr<tinygpu::Surface<RGB_T>> imageFor(uint32_t record, size_t maxW, size_t maxH) {
    for (const CachedImage& c : imageCache_) {
      if (c.record == record && c.maxW == maxW && c.maxH == maxH) return c.pic;
    }
    std::shared_ptr<tinygpu::Surface<RGB_T>> pic;
    uint32_t len = 0;
    if (record != kNoRecord && doc_.recordLength(record, len) == Error::None && len > 0) {
      std::vector<uint8_t> bytes(len);
      size_t n = 0;
      if (doc_.readRecord(record, bytes.data(), bytes.size(), n) == Error::None) {
        pic = decodeImageFit<RGB_T>(bytes.data(), n, maxW, maxH);
      }
    }
    if (imageCache_.size() >= kImageCache) imageCache_.erase(imageCache_.begin());
    imageCache_.push_back(CachedImage{record, maxW, maxH, pic});
    return pic;
  }

  /// \brief Shows an image full screen; a tap closes it.
  void openImage(uint32_t record) {
    const size_t w = app_.width(), h = app_.height();
    std::shared_ptr<tinygpu::Surface<RGB_T>> pic = imageFor(record, w, h);
    if (!pic) return;
    imageView_.setImage(pic);
    imageView_.bounds = tinymd::Bounds(0, 0, static_cast<int32_t>(w), static_cast<int32_t>(h));
    app_.screen().presentDialog(imageView_);
  }

  Doc& doc_;
  // the themes must outlive the app: the screen keeps a pointer to them
  // the text is drawn with TinyFonts (Latin-1 characters, unlike the bitmap fonts)
  TinyGPUFont<RGB_T> labelFont_{Lato8};
  TinyGPUFont<RGB_T> bodyFont_{Lato10};
  TinyGPUFont<RGB_T> titleFont_{Lato16};
  TinyGPUFont<RGB_T> headlineFont_{Lato32};
  tinymd::MaterialTheme<RGB_T> darkTheme_ = tinymd::defaultDarkTheme<RGB_T>();
  tinymd::MaterialTheme<RGB_T> lightTheme_ = tinymd::defaultTheme<RGB_T>();
  tinymd::App<RGB_T> app_;
  PageTextBlock text_;
  ImageView imageView_;
  tinymd::Button<RGB_T> prev_;
  tinymd::Button<RGB_T> next_;
  tinymd::AppBar<RGB_T> appBar_;
  tinymd::Label<RGB_T> pageLabel_;
  tinymd::IconButton<RGB_T> menuButton_;
  tinymd::Menu<RGB_T> menu_;
  tinymd::ListItem<RGB_T> startItem_;
  tinymd::ListItem<RGB_T> openItem_;
  tinymd::FileDialog<RGB_T> fileDialog_;
  tinymd::ListItem<RGB_T> bookmarksItem_;
  tinymd::Container<RGB_T> bookmarksPanel_;
  tinymd::Card<RGB_T> bookmarksBackground_;
  std::vector<std::unique_ptr<tinymd::ListItem<RGB_T>>> bookmarkRows_;
  struct CachedImage {
    uint32_t record;
    size_t maxW;
    size_t maxH;
    std::shared_ptr<tinygpu::Surface<RGB_T>> pic;
  };
  static constexpr size_t kImageCache = 4;
  std::vector<CachedImage> imageCache_;
  std::vector<Bookmark> bookmarks_;
  std::vector<ReadingPosition> history_;  // the pages that links were followed from
  uint32_t base_ = 0;                     // the number of pages before starts_[0]
  std::string bookKey_;                   // the open book (see bookKey()); empty while loading
  std::vector<std::pair<std::string, ReadingPosition>> recent_;  // see rememberPosition()
  tinymd::ListItem<RGB_T> settingsItem_;
  tinymd::ListItem<RGB_T> aboutItem_;
  tinymd::ListItem<RGB_T> closeItem_;
  tinymd::Dialog<RGB_T> about_;
  tinymd::Button<RGB_T> aboutOk_;
  tinymd::Container<RGB_T> settings_;
  tinymd::Card<RGB_T> settingsBackground_;
  tinymd::Label<RGB_T> settingsTitle_;
  tinymd::Label<RGB_T> darkLabel_;
  tinymd::Switch<RGB_T> darkSwitch_;
  tinymd::Label<RGB_T> buttonsLabel_;
  tinymd::Switch<RGB_T> buttonsSwitch_;
  tinymd::Label<RGB_T> pageNumberRowLabel_;
  tinymd::Switch<RGB_T> pageNumberSwitch_;
  tinymd::Label<RGB_T> settingsHint_;
  tinymd::Button<RGB_T> settingsDone_;
  MobiCover<RGB_T, Doc> cover_;

  /// The page below the title bar without drawing: a swipe left or right
  /// that does not start on the text (e.g. in its margins) turns the page.
  /// A double tap is reported as such (onDoubleTap), not as a second tap.
  class PageGestureArea : public tinymd::GestureArea<RGB_T> {
   public:
    std::function<void()> onDoubleTap;
    bool onGesture(const tinygpu::GestureEvent& event) override {
      if (event.type == tinygpu::GestureType::kDoubleTap) {
        if (event.phase != tinygpu::GesturePhase::kEnded || !onDoubleTap) return false;
        onDoubleTap();
        return true;
      }
      return tinymd::GestureArea<RGB_T>::onGesture(event);
    }
  };
  PageGestureArea swipeArea_;

  /// The modal open dialog as presented to the screen: a scrim over the whole
  /// screen, then the panel of the dialog. Its children are those of the panel,
  /// so the direct (banded) render path still draws them one by one.
  class ModalHost : public tinymd::Widget<RGB_T> {
   public:
    tinymd::Widget<RGB_T>* inner = nullptr;
    void draw(tinygpu::ISurface<RGB_T>& target) override {
      tinymd::drawScrim(target);
      if (inner != nullptr) inner->draw(target);
    }
    void drawBackground(tinygpu::ISurface<RGB_T>& target) override {
      tinymd::drawScrim(target);
      if (inner != nullptr) inner->drawBackground(target);
    }
    int childCount() const override { return inner != nullptr ? inner->childCount() : 0; }
    tinymd::Widget<RGB_T>* child(int index) override { return inner != nullptr ? inner->child(index) : nullptr; }
    bool onGesture(const tinygpu::GestureEvent& event) override {
      return inner != nullptr && inner->onGesture(event);
    }
    bool update(uint32_t nowMs) override { return inner != nullptr && inner->update(nowMs); }
    bool isDraggable() const override { return inner != nullptr && inner->isDraggable(); }
    bool isDraggableAt(int32_t x, int32_t y) const override { return inner != nullptr && inner->isDraggableAt(x, y); }
    // setTheme() is not passed on: the panel keeps the dialog theme
  };
  ModalHost modalHost_;
  bool modal_ = false;  // modalFileDialog as of begin()
  bool titleBarVisible_ = true;
  tinymd::Typography<RGB_T> dialogTypography_;
  bool hasDialogTypography_ = false;

  MaterialTheme<RGB_T> dialogTheme_;  // see dialogTheme(): the widgets keep a pointer to it

  /// \brief The theme of the dialogs: the reader's, with setDialogTypography().
  /// A member (updated here), as the widgets keep a pointer to their theme.
  const MaterialTheme<RGB_T>& dialogTheme() {
    dialogTheme_ = dark_ ? darkTheme_ : lightTheme_;
    if (hasDialogTypography_) dialogTheme_.typography = dialogTypography_;
    return dialogTheme_;
  }
  /// \brief Updates the theme of the dialogs, also of one that is open.
  void applyDialogTheme() {
    const MaterialTheme<RGB_T>& theme = dialogTheme();
    fileDialog_.setTheme(theme);
    bookmarksPanel_.setTheme(theme);
  }
  /// \brief The key of the open book (for loadPosition/storePosition): a
  /// hash of its title, author and structure, e.g. "1a2b3c4d".
  std::string bookKey() {
    uint32_t h = 2166136261u;  // FNV-1a
    auto add = [&h](const void* data, size_t n) {
      const uint8_t* p = static_cast<const uint8_t*>(data);
      for (size_t i = 0; i < n; ++i) {
        h ^= p[i];
        h *= 16777619u;
      }
    };
    const Metadata& md = doc_.metadata();
    add(md.title, strlen(md.title));
    add("\n", 1);
    add(md.author, strlen(md.author));
    const Info& info = doc_.info();
    const uint32_t fields[] = {info.textLength, info.recordCount, info.coverRecord};
    add(fields, sizeof(fields));
    char key[12];
    snprintf(key, sizeof(key), "%08lx", static_cast<unsigned long>(h));
    return key;
  }

  /// \brief The last position of the book: from loadPosition, else from the
  /// recently opened books.
  bool findPosition(const std::string& key, ReadingPosition& pos) {
    if (loadPosition && loadPosition(key, pos) && pos.valid()) return true;
    for (const auto& r : recent_) {
      if (r.first == key) {
        pos = r.second;
        return pos.valid();
      }
    }
    return false;
  }

  /// \brief Remembers the shown page as the last position of the open book
  /// (if it changed): in recent_ and with storePosition.
  void rememberPosition() {
    if (bookKey_.empty() || starts_.empty()) return;  // no book, or it is loaded
    ReadingPosition pos = readingPosition();
    auto it = recent_.begin();
    while (it != recent_.end() && it->first != bookKey_) ++it;
    if (it != recent_.end()) {
      const ReadingPosition& old = it->second;
      if (old.cover == pos.cover && old.pageNumber() == pos.pageNumber() && old.starts.back() == pos.starts.back()) {
        return;  // the same page: nothing to store
      }
      recent_.erase(it);
    } else if (recent_.size() >= kMaxRecentBooks) {
      recent_.erase(recent_.begin());  // the book that was opened longest ago
    }
    recent_.emplace_back(bookKey_, pos);
    if (storePosition) storePosition(bookKey_, recent_.back().second);
  }

  /// \brief A tap followed a link or opened an image (see takeFollowed()).
  void noteFollowed() {
    followed_ = true;
    followedAt_ = tinymd::App<RGB_T>::nowMillis();
  }
  /// \brief True if the last tap followed a link or opened an image so recently
  /// that the tap now is the second of a double tap with it; clears it. The
  /// time limit drops a state that a tap on another widget left behind.
  bool takeFollowed() {
    const tinygpu::GestureDetector& g = app_.gestures();
    const uint32_t window = static_cast<uint32_t>(g.doubleTapMaxGapMs) + g.tapMaxDurationMs;
    const bool recent = followed_ && tinymd::App<RGB_T>::nowMillis() - followedAt_ <= window;
    followed_ = false;
    return recent;
  }
  /// \brief Opens the dialog at dir with the bounds for the current screen size.
  void showFileDialog(const std::string& dir) {
    const int32_t w = app_.width();
    const int32_t h = app_.height();
    if (modal_) {
      fileDialog_.open(tinymd::Bounds(8, 8, w - 16, h - 16), fileDialogTitle.c_str(), dir, bookExtensions);
      // the host draws the scrim; it keeps the dialog theme of the panel
      modalHost_.bounds = tinymd::Bounds(0, 0, w, h);
    } else {
      fileDialog_.open(tinymd::Bounds(8, titleHeight() + 4, w - 16, h - titleHeight() - 12), fileDialogTitle.c_str(),
                       dir, bookExtensions);
    }
    fileDialog_.panel().visible = true;  // hidden by hideFileDialog()
  }
  /// \brief The state of a closed dialog (without dismissing it from the screen).
  void hideFileDialog() {
    fileDialogOpen_ = false;
    fileDialog_.panel().visible = false;
    setPageInputEnabled(true);
  }
  /// \brief True if the screen presents the modal dialog (and not another one).
  bool modalPresented() const { return screen_ != nullptr && screen_->presentedDialog() == &modalHost_; }
  /// \brief The board changed its size (e.g. a viewport that became full
  /// screen): the layout, the shown page and an open dialog follow it.
  void resized() {
    lastW_ = app_.width();
    lastH_ = app_.height();
    layout();
    if (!starts_.empty() && !coverShown_) {
      starts_.resize(current_ + 1);  // the pages after it are fitted again
      showPage(current_);
    }
    if (fileDialogOpen_) showFileDialog(fileDialog_.directory());
    app_.screen().invalidate();
  }
  /// \brief The page below the open dialog does not react to gestures
  /// (e.g. a swipe in the strip beside the dialog).
  void setPageInputEnabled(bool on) {
    text_.enabled = on;
    swipeArea_.enabled = on;
  }
  std::vector<Position> candidateEnds_;  // see readCandidate()
  std::vector<uint32_t> rawIndex_;       // see setText(): the raw index of each shown character
  bool coverShown_ = false;
  bool reopenDialog_ = false;
  bool fileDialogOpen_ = false;
  bool closeRequested_ = false;  // onClose is called by update()
  bool followed_ = false;        // see noteFollowed()
  uint32_t followedAt_ = 0;
  tinymd::Screen<RGB_T>* screen_ = nullptr;  // see modalPresented()
  size_t lastW_ = 0, lastH_ = 0;             // the size of the layout (see resized())
  bool dark_ = true;
  bool buttonsVisible_ = false;
  bool pageNumberVisible_ = true;
  std::string bookTitle_;
  std::string aboutText_;
  std::vector<Position> starts_;  // page starts known so far: starts_[0] is the first page
  uint32_t current_ = 0;  // index of the shown page
};

}  // namespace tinymobi
