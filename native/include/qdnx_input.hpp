#pragma once

#include "qdnx_view.hpp"

namespace qdnx {

struct Point { int x = 0, y = 0; };
enum class TouchCommand {
    None, Confirm, Back, Secondary, Logout, Exit, Previous, Next, FilesTab, RecentTab, ProfileTab, FileRow,
    Scroll, Fullscreen, VideoOptions, Pause, Seek, Controls, Speed, Quality, Aspect, Track, Decoder,
    Diagnostics, Mode, Scrub, ScrubCancel, PlayerConfig, ConfigField, ConfigTab,
    RefreshProfile, ParentFolder, FileNameScroll, TextPrevious, TextNext, Hardware,
    PdfPrevious, PdfNext, PdfZoomIn, PdfZoomOut, PdfFit, PdfPan,
    WiliControl, WiliItem, WiliScroll, WiliVolume, WiliRetryQuality,
    SortMenu, SortColumn, SortFlip,
    RecentVideoCard, RecentVideoScroll, RecentOpenRow, RecentOpenScroll, RecentClear
};

struct TouchAction {
    TouchCommand command = TouchCommand::None;
    int value = 0;
    double fraction = 0.;
    Point delta{};
};

TouchAction touchAction(const View& view, Point first, Point last);

enum class BrowserKey { Left, Right, Up, Down, Confirm, Back };
struct BrowserStep {
    Screen screen;
    BrowserFocus focus;
    bool handled = false;
    TouchCommand action = TouchCommand::None;
};
BrowserStep browserStep(Screen screen, BrowserFocus focus, BrowserKey key);

// Actions commit once on release. Scrubbing and PDF panning update locally while held.
class TouchInput {
public:
    TouchAction update(const View& view, unsigned fingers, Point point);
    TouchAction interrupt(unsigned fingers); // A controller press takes priority until the finger is lifted.

private:
    Point first_{}, last_{};
    Screen screen_ = Screen::Welcome;
    Modal modal_ = Modal::None;
    bool touching_ = false, blocked_ = false, full_ = false, waiting_ = false, scrubbing_ = false;
    bool panningPdf_ = false;
};

}
