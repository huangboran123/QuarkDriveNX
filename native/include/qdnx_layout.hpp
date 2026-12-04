#pragma once
#include "qdnx_features.hpp"

namespace qdnx {

struct Box {
    int x, y, w, h;
    constexpr int right() const { return x + w; }
    constexpr int bottom() const { return y + h; }
    constexpr int middle() const { return x + w / 2; }
    constexpr bool contains(int px, int py) const { return px >= x && px < right() && py >= y && py < bottom(); }
};

namespace layout {
inline constexpr Box Login{797, 107, 397, 483};
inline constexpr Box LoginPrimary{828, 421, 335, 51}, LoginAlternate{828, 487, 335, 37};
inline constexpr int Rail = 78, FooterY = 659;
inline constexpr Box FilesTab{13, 106, 51, 61}, ProfileTab{13, 181, 51, 63}, RailLogout{8, 568, 62, 71};
inline constexpr Box AppExit{1139, 664, 141, 55}, FooterBack{20, 666, 330, 47};
inline constexpr Box DirectoryUp{735, 144, 184, 40}, Refresh{1010, 104, 96, 39}, FileOpen{1117, 104, 129, 39};
inline constexpr Box FileDiag{857, 104, 140, 39};
inline constexpr Box NetPanel{266, 136, 748, 448}, NetRun{778, 520, 200, 42}, NetClose{650, 520, 113, 42};
inline constexpr int RowsY = 239, RowHeight = 50, RowW = 1137;
inline constexpr Box Previous{947, 610, 106, 36}, Next{1141, 610, 105, 36};
inline constexpr Box ProfileRefresh{1109, 97, 132, 43}, ProfileRemember{890, 444, 317, 48};
inline constexpr Box ProfileLogout{890, 548, 317, 48};
inline constexpr Box Dialog{331, 183, 618, 354};
inline constexpr Box NeutralBack{665, 457, 104, 45}, Confirm{781, 457, 136, 45};
inline constexpr Box ActionBack{363, 456, 105, 45}, ActionDownload{594, 456, 163, 45}, ActionPlay{768, 456, 149, 45};
inline constexpr Box LoadingCancel{790, 456, 128, 45};
inline constexpr Box VideoArea{160, 82, 960, 540};
inline constexpr Box VideoFull{1142, 112, 114, 40}, VideoSettings{1142, 163, 114, 40},
                     VideoPause{1142, 214, 114, 40}, VideoBack{1142, 265, 114, 40}, VideoDiag{1142, 316, 114, 40};
inline constexpr Box TextPrev{506, 670, 163, 42}, TextNext{683, 670, 166, 42};
inline constexpr Box PdfViewport{38, 82, 1018, 546}, PdfPrevious{1080, 159, 166, 48},
                     PdfNext{1080, 219, 166, 48}, PdfZoomIn{1080, 326, 166, 48},
                     PdfZoomOut{1080, 386, 166, 48}, PdfFit{1080, 452, 166, 48};
inline constexpr Box DiagHardware{496, 574, 179, 44};
inline constexpr Box SeekWindow{236, 621, 808, 38};
inline constexpr Box FullPanel{33, 553, 1214, 140}, FullPause{61, 632, 152, 38},
                     FullDiag{742, 632, 133, 38}, FullSettings{888, 632, 143, 38}, FullExit{1043, 632, 174, 38},
                     SeekFull{142, 584, 994, 38};
inline constexpr Box Diagnostics{183, 83, 914, 562}, DiagMode{689, 574, 246, 44}, DiagClose{945, 574, 112, 44};
#if defined(QDNX_COMBINED)
inline constexpr Box Options{148, 48, 984, 622}, OptionsClose{968, 603, 132, 43}, OptionsDiag{180, 603, 177, 43};
inline constexpr Box OptionsConfig{369, 603, 211, 43};
#if defined(QDNX_CLOUD_QUALITY_UI)
inline constexpr Box QualityWaitCancel{564, 393, 152, 44};
#endif
#if defined(QDNX_WILI_SETTINGS)
inline constexpr Box ConfigSidebar{0, 83, 268, 560};
inline constexpr Box ConfigClose{1082, 663, 145, 43}, ConfigDiagnostics{870, 663, 190, 43};
constexpr Box configTabBox(int i) { return {18, 116 + i * 75, 232, 63}; }
constexpr Box configRowBox(int i) { return {313, 156 + i * 69, 915, 58}; }
constexpr Box configBox(int i) { return {919, configRowBox(i).y + 6, 295, 46}; }
#else
inline constexpr Box ConfigPanel{194, 63, 892, 594};
inline constexpr Box ConfigClose{912, 589, 136, 43};
constexpr Box configBox(int i) { return {767, 179 + i * 61, 281, 44}; }
#endif
constexpr Box speedBox(int i) { return {180 + 155 * i, 163, 145, 43}; }
constexpr Box qualityBox(int i) { return {180 + 207 * i, 247, 193, 43}; }
constexpr Box aspectBox(int i) { return {180 + 155 * i, 331, 145, 43}; }
constexpr Box trackBox(int i) { return {180 + 464 * i, 415, 455, 43}; }
constexpr Box decoderBox(int i) { return {180 + 245 * i, 499, 232, 43}; }
#else
inline constexpr Box Options{260, 117, 760, 482}, OptionsClose{844, 526, 132, 42}, OptionsDiag{294, 526, 177, 42};
constexpr Box speedBox(int i) { return {294 + 116 * i, 247, 106, 46}; }
constexpr Box qualityBox(int i) { return {294 + 232 * i, 368, 213, 46}; }
#endif
}

namespace name_dialog_layout {
inline constexpr int LineHeight = 30, VisibleLines = 6;
inline constexpr Box Panel{245, 142, 790, 436}, Title{277, 158, 726, 48}, Divider{277, 215, 726, 1};
inline constexpr Box NamePanel{277, 231, 726, 203}, Name{332, 242, 646, LineHeight * VisibleLines};
inline constexpr Box Detail{277, 445, 482, 37}, ScrollHint{765, 445, 238, 37};
inline constexpr Box Back{277, 497, 105, 45}, Download{680, 497, 163, 45},
                     Play{854, 497, 149, 45}, Save{843, 497, 160, 45};
constexpr int lastTop(int rowCount) { return rowCount > VisibleLines ? rowCount - VisibleLines : 0; }
constexpr int scrollTop(int top, int rows, int delta) {
    const auto next = top + delta, max = lastTop(rows);
    return next < 0 ? 0 : next > max ? max : next;
}
}

namespace sort_dialog_layout {
inline constexpr int Count = 4, RowHeight = 52;
inline constexpr Box Panel{365, 142, 550, 436};
inline constexpr Box Title{397, 158, 486, 44};
inline constexpr Box Subtitle{397, 198, 486, 26};
inline constexpr Box Divider{397, 232, 486, 1};
inline constexpr Box Back{397, 502, 106, 45}, Flip{520, 502, 184, 45}, Apply{738, 502, 145, 45};
constexpr Box row(int i) { return {397, 248 + i * (RowHeight + 6), 486, RowHeight}; }
}

namespace browser_layout {
inline constexpr int ContentX = 148, ContentRight = 1238, FooterY = 661;
inline constexpr Box Sidebar{0, 0, 116, FooterY};
inline constexpr Box FilesTab{12, 124, 92, 76}, RecentTab{12, 210, 92, 76}, ProfileTab{12, 296, 92, 76};
#if defined(QDNX_WILI_SETTINGS)
inline constexpr Box Diagnostics{31, 526, 54, 54}, PlayerConfig{31, 588, 54, 54};
#else
inline constexpr Box Diagnostics{12, 556, 92, 76};
#if defined(QDNX_COMBINED)
inline constexpr Box PlayerConfig{12, 467, 92, 76};
#endif
#endif
inline constexpr Box DirectoryUp{780, 49, 146, 47}, SortButton{938, 49, 146, 47}, Refresh{1096, 49, 142, 47};
inline constexpr int RowY = 176, RowHeight = 57;
// Row-relative column rectangles; the header uses the same anchors.
inline constexpr Box NameColumn{60, 1, 526, RowHeight - 3}, SizeColumn{598, 1, 118, RowHeight - 3},
                     TypeColumn{738, 1, 106, RowHeight - 3}, TimeColumn{856, 1, 188, RowHeight - 3};
inline constexpr Box HeaderName{ContentX + 60, 128, 526, 42}, HeaderSize{ContentX + 598, 128, 118, 42},
                     HeaderType{ContentX + 738, 128, 106, 42}, HeaderTime{ContentX + 856, 128, 188, 42};
constexpr Box row(int index) { return {ContentX, RowY + index * RowHeight, ContentRight - ContentX, RowHeight}; }
constexpr Box rows(int count) { return {ContentX, RowY, ContentRight - ContentX, RowHeight * count}; }
inline constexpr Box Previous{907, 602, 101, 44}, PageNumber{1012, 602, 116, 44}, Next{1132, 602, 106, 44};
inline constexpr Box ProfileLogout{852, 484, 367, 52};
inline constexpr Box FooterA{665, 670, 144, 43}, FooterB{819, 670, 112, 43},
                     FooterX{941, 670, 111, 43}, AppExit{1094, 670, 144, 43};
}

namespace recent_layout {
inline constexpr int CardCount = 4, CardW = 258, CardH = 208, CardGap = 19, ThumbH = 145;
inline constexpr Box ClearButton{938, 49, 146, 47};
inline constexpr Box VideoSection{148, 126, 1090, 248};
inline constexpr Box VideoStrip{148, 160, 1090, CardH};
constexpr Box videoCard(int i) { return {148 + i * (CardW + CardGap), 160, CardW, CardH}; }
inline constexpr int OpenY = 416, OpenRowH = 45, OpenCount = 4;
inline constexpr Box OpenPanel{148, OpenY, 1090, OpenRowH * OpenCount};
constexpr Box openRow(int i) { return {148, OpenY + i * OpenRowH, 1090, OpenRowH}; }
}
}
