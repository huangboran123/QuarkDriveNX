#include "qdnx_view.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <unordered_map>

#include "qdnx_brand.hpp"
#include "qdnx_file_appearance.hpp"
#include "qdnx_layout.hpp"
#include "util.hpp"

#ifdef QDNX_BOREALIS
// Keep the legacy renderer's rasterizer separate from the NanoVG font atlas.
#define STBTT_STATIC
#endif
#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"

namespace qdnx {
namespace {

using Pixel = std::uint32_t;
constexpr Pixel hex(unsigned rgb) {
    return 0xff000000u | (rgb >> 16) | (rgb & 0x00ff00u) | ((rgb & 0xffu) << 16);
}

constexpr Pixel White = hex(0xffffff); // QR paper and text on the solid primary button.

struct RasterPalette {
    Pixel Panel = White, Ink = hex(0x141922), Sub = hex(0x485367), Muted = hex(0x627087);
    Pixel Blue = hex(0x1052ff), Primary = hex(0x1052ff), SoftBlue = hex(0xeaf1ff), LineBlue = hex(0xcddcff);
    Pixel Border = hex(0xe5eaf0), Ground = hex(0xf7f9fc), Sidebar = hex(0xf5f8fd);
    Pixel Success = hex(0x157045), Warning = hex(0xaa4818);
};

RasterPalette rasterPalette(ThemeMode theme) {
    if (theme == ThemeMode::Light) return {};
    const auto t = themeColors(theme);
    return {hex(t.surface), hex(t.ink), hex(t.sub), hex(t.muted), hex(t.accent), hex(t.primary), hex(t.tint),
            hex(t.track), hex(t.line), hex(t.canvas), hex(t.rail), hex(t.success), hex(t.danger)};
}

using namespace layout;
constexpr Box ScanArea{Login.middle() - 162, 199, 324, 324};

enum class Icon { Phone, Pad, Download, Scan, Files, Exit, Chevron, Shield, Person, Lock };
enum class KeyStyle { Main, Secondary, Disabled };

bool loadFont(stbtt_fontinfo& font, const void* data, std::size_t n) {
    if (!data || n < 16) return false;
    const auto* raw = static_cast<const unsigned char*>(data);
    const int off = stbtt_GetFontOffsetForIndex(raw, 0);
    return off >= 0 && static_cast<std::size_t>(off) < n && stbtt_InitFont(&font, raw, off);
}

Pixel blend(Pixel dst, Pixel src, unsigned coverage) {
    if (coverage == 0) return dst;
    if (coverage >= 255) return src;
    const unsigned inverse = 255 - coverage;
    Pixel out = 0xff000000u;
    for (unsigned shift : {0u, 8u, 16u}) {
        const unsigned a = (dst >> shift) & 255, b = (src >> shift) & 255;
        out |= ((a * inverse + b * coverage + 127) / 255) << shift;
    }
    return out;
}

float smooth(float t) {
    t = std::clamp(t, 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}

// The glow and light-blue gradient are rendered natively; the reference image is not an asset.
std::vector<Pixel> heroBackground(ThemeMode theme) {
    constexpr std::array<int, 5> stops{0, 180, 320, 480, 619};
    constexpr std::array<Pixel, 5> lightLeft{hex(0xd3edfe), hex(0xc8e8fc), hex(0xd9ecfd), hex(0xe9f2fe), hex(0xf2f5fd)};
    constexpr std::array<Pixel, 5> lightRight{hex(0xb4e0fa), hex(0xc2e5fd), hex(0xd6ebfd), hex(0xe8f1fe), hex(0xf2f5fd)};
    constexpr std::array<Pixel, 5> darkLeft{hex(0x112439), hex(0x162b48), hex(0x19293e), hex(0x17202e), hex(0x171d27)};
    constexpr std::array<Pixel, 5> darkRight{hex(0x102d4a), hex(0x112c47), hex(0x14273e), hex(0x171f2c), hex(0x171d27)};
    const bool dark = theme == ThemeMode::Dark;
    const auto& left = dark ? darkLeft : lightLeft;
    const auto& right = dark ? darkRight : lightRight;
    struct Light { float arch, horizon, a, b; };
    std::array<Light, Width> lines{};
    for (int x = 0; x < Width; ++x) {
        const float shift = static_cast<float>(x - 214), h = static_cast<float>(x - 624);
        lines[x] = {107.f + .00102f * shift * shift, 302.f + .00029f * h * h,
                    smooth((x - 125.f) / 195.f) * smooth((668.f - x) / 115.f),
                    smooth((x - 601.f) / 88.f) * smooth((1380.f - x) / 320.f)};
    }
    std::vector<Pixel> result(Width * Height);
    std::size_t stop = 0;
    for (int y = 0; y < Height; ++y) {
        while (stop < stops.size() - 2 && y > stops[stop + 1]) ++stop;
        const auto rowT = static_cast<unsigned>(std::clamp(
            (y - stops[stop]) * 255 / (stops[stop + 1] - stops[stop]), 0, 255));
        const auto l = blend(left[stop], left[stop + 1], rowT);
        const auto r = blend(right[stop], right[stop + 1], rowT);
        for (int x = 0; x < Width; ++x) {
            const auto& arc = lines[x];
            const float p = std::abs(y - arc.arch), q = std::abs(y - arc.horizon);
            const float glow = arc.a * (18.f * smooth(1.f - p / 28.f) + 125.f * smooth(1.f - p / 4.f)) +
                               arc.b * (39.f * smooth(1.f - q / 34.f) + 105.f * smooth(1.f - q / 4.f));
            const float bx = (x - 81.f) / 320.f, by = (y - 18.f) / 240.f;
            const float haze = 50.f * smooth(1.f - bx * bx - by * by);
            result[static_cast<std::size_t>(y) * Width + x] =
                blend(blend(l, r, static_cast<unsigned>(x * 255 / (Width - 1))), dark ? hex(0x3e6fa2) : White,
                      static_cast<unsigned>(std::min(255.f, (glow + haze) * (dark ? .5f : 1.f))));
        }
    }
    return result;
}

struct Glyph {
    int w = 0, h = 0, x = 0, y = 0, advance = 0;
    std::vector<unsigned char> bitmap;
};

int printable(int cp) {
    if (cp < 0x20 || (cp >= 0x7f && cp <= 0x9f) || cp == 0x061c ||
        (cp >= 0x200b && cp <= 0x200f) || (cp >= 0x2028 && cp <= 0x202e) ||
        (cp >= 0x2060 && cp <= 0x206f) || cp == 0xfeff) return ' ';
    return cp;
}

std::string clockLabel(double seconds) {
    if (!std::isfinite(seconds)) return "--:--";
    const auto s = static_cast<int>(std::clamp(seconds, 0., 3599999.));
    char stamp[20];
    if (s >= 3600) std::snprintf(stamp, sizeof(stamp), "%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60);
    else std::snprintf(stamp, sizeof(stamp), "%02d:%02d", s / 60, s % 60);
    return stamp;
}

std::string speedLabel(double speed) {
    char out[24];
    std::snprintf(out, sizeof(out), "%.2g", speed);
    if (speed == 1.25) return "1.25×";
    return std::string(out) + "×";
}

std::string decimal(double value) {
    char out[40];
    std::snprintf(out, sizeof(out), "%.1f", value);
    return out;
}

std::string ms(std::optional<Tick> value) {
    if (!value) return "—";
    if (*value < 1000) return "<1 ms";
    return std::to_string(*value / 1000) + " ms";
}

std::string averageMs(const FrameTiming& timing) {
    return timing.count ? decimal(static_cast<double>(timing.total) / timing.count / 1000.) + " ms" : "—";
}

const char* modeName(PlaybackMode mode) {
    return mode == PlaybackMode::Reference ? "0.3.0 参考" : mode == PlaybackMode::Trial512 ? "512 KiB 试验" : "优化";
}

}

bool QrImage::make(std::string_view address) {
    std::array<std::uint8_t, qrcodegen_BUFFER_LEN_FOR_VERSION(Max)> tmp{};
    std::string text(address);
    const bool ok = qrcodegen_encodeText(text.c_str(), tmp.data(), data.data(), qrcodegen_Ecc_MEDIUM,
                                       qrcodegen_VERSION_MIN, Max, qrcodegen_Mask_AUTO, true);
    forget(text);
    std::fill(tmp.begin(), tmp.end(), 0);
    if (!ok) data.fill(0);
    return ok;
}

struct Renderer::Impl : private RasterPalette {
    std::vector<Pixel> frame = std::vector<Pixel>(Width * Height);
    std::vector<Pixel> sky;
    std::unordered_map<std::uint32_t, Glyph> cache;
    stbtt_fontinfo latin{}, cjk{};
    bool hasLatin = false, hasCjk = false;
    ThemeMode theme_ = ThemeMode::Light;

    Pixel tone(Pixel light, Pixel dark) const { return theme_ == ThemeMode::Dark ? dark : light; }

    const Glyph& glyph(int cp, int size) {
        cp = printable(cp);
        const auto key = (static_cast<std::uint32_t>(size) << 21) | static_cast<unsigned>(cp);
        if (const auto found = cache.find(key); found != cache.end()) return found->second;
        Glyph g;
        const stbtt_fontinfo* font = nullptr;
        int index = 0;
        if (hasCjk && cp >= 0x3000) {
            index = stbtt_FindGlyphIndex(&cjk, cp);
            if (index) font = &cjk;
        }
        if (!font && hasLatin) {
            index = stbtt_FindGlyphIndex(&latin, cp);
            if (index || !hasCjk) font = &latin;
        }
        if (!font && hasCjk) { font = &cjk; index = stbtt_FindGlyphIndex(&cjk, cp); }
        if (font) {
            if (!index) index = stbtt_FindGlyphIndex(font, 0x25a1);
            const float scale = stbtt_ScaleForMappingEmToPixels(font, static_cast<float>(size));
            int advance = 0;
            stbtt_GetGlyphHMetrics(font, index, &advance, nullptr);
            g.advance = std::max(1, static_cast<int>(std::round(advance * scale)));
            auto* raster = stbtt_GetGlyphBitmap(font, scale, scale, index, &g.w, &g.h, &g.x, &g.y);
            if (raster) {
                g.bitmap.assign(raster, raster + g.w * g.h);
                stbtt_FreeBitmap(raster, nullptr);
            }
        } else g.advance = size / 2;
        return cache.emplace(key, std::move(g)).first->second;
    }

    int measure(std::string_view s, int em) {
        int width = 0;
        while (!s.empty()) {
            const auto r = cloud::utf8(s);
            width += glyph(r.value, em).advance;
            s.remove_prefix(r.length);
        }
        return width;
    }

    void pixel(int x, int y, Pixel color, unsigned a = 255) {
        if (x < 0 || x >= Width || y < 0 || y >= Height || !a) return;
        auto& dest = frame[static_cast<std::size_t>(y) * Width + x];
        dest = blend(dest, color, a);
    }

    void drawGlyph(const Glyph& g, int x, int baseline, Pixel color, int clip, int weight) {
        if (g.bitmap.empty()) return;
        const int left = x + g.x, y = baseline + g.y;
        for (int row = 0; row < g.h; ++row) {
            const auto* shade = g.bitmap.data() + static_cast<std::size_t>(row) * g.w;
            for (int col = 0; col < g.w + weight && left + col < clip; ++col) {
                unsigned a = col < g.w ? shade[col] : 0;
                for (int i = 1; i <= weight && col >= i; ++i) {
                    if (col - i < g.w) a = std::max(a, static_cast<unsigned>(shade[col - i]));
                }
                pixel(left + col, y + row, color, a);
            }
        }
    }

    void text(int x, int baseline, std::string_view s, int em, Pixel color,
              int span = Width, int weight = 0) {
        const int edge = std::min(Width, x + span);
        const bool cut = measure(s, em) > span;
        const int more = cut ? glyph(0x2026, em).advance : 0;
        while (!s.empty()) {
            const auto r = cloud::utf8(s);
            const auto& g = glyph(r.value, em);
            if (x + g.advance + more > edge) {
                if (cut && x + more <= edge) drawGlyph(glyph(0x2026, em), x, baseline, color, edge, weight);
                return;
            }
            drawGlyph(g, x, baseline, color, edge, weight);
            x += g.advance;
            s.remove_prefix(r.length);
        }
    }

    void centered(Box box, int baseline, std::string_view s, int em, Pixel color, int weight = 0) {
        const int actual = std::min(box.w, measure(s, em));
        text(box.middle() - actual / 2, baseline, s, em, color, actual, weight);
    }

    void twoLines(Box box, int baseline, std::string_view s, int em, Pixel color) {
        std::size_t length = 0;
        int advance = 0;
        while (length < s.size()) {
            const auto r = cloud::utf8(s.substr(length));
            advance += glyph(r.value, em).advance;
            if (advance > box.w) break;
            length += r.length;
        }
        if (length == s.size() || !length) centered(box, baseline, s, em, color);
        else {
            centered(box, baseline - 9, s.substr(0, length), em, color);
            auto tail = s.substr(length);
            while (!tail.empty() && tail.front() == ' ') tail.remove_prefix(1);
            centered(box, baseline + 12, tail, em, color);
        }
    }

    void line(int x, int y, int w, Pixel color, unsigned alpha = 255) {
        if (w <= 0 || y < 0 || y >= Height || x >= Width || x + w <= 0) return;
        auto* row = frame.data() + static_cast<std::size_t>(y) * Width;
        auto* begin = row + std::max(x, 0);
        auto* end = row + std::min(x + w, Width);
        if (alpha == 255) std::fill(begin, end, color);
        else for (auto* px = begin; px < end; ++px) *px = blend(*px, color, alpha);
    }

    void round(Box b, int radius, Pixel color, unsigned alpha = 255) {
        if (b.w <= 0 || b.h <= 0 || b.y >= Height || b.bottom() <= 0) return;
        const int r = std::min({radius, b.w / 2, b.h / 2});
        for (int j = std::max(0, -b.y); j < std::min(b.h, Height - b.y); ++j) {
            const int i = std::min(j, b.h - 1 - j);
            if (i >= r) {
                line(b.x, b.y + j, b.w, color, alpha);
                continue;
            }
            const float d = r - i - .5f;
            const float inset = r - std::sqrt(r * r - d * d);
            const int trim = static_cast<int>(inset);
            const unsigned edge = static_cast<unsigned>((1.f - (inset - trim)) * alpha);
            line(b.x + trim + 1, b.y + j, b.w - trim * 2 - 2, color, alpha);
            pixel(b.x + trim, b.y + j, color, edge);
            pixel(b.right() - trim - 1, b.y + j, color, edge);
        }
    }

    void outline(Box b, int r, Pixel fill = 0, Pixel stroke = 0) {
        round(b, r, stroke ? stroke : Border);
        round({b.x + 1, b.y + 1, b.w - 2, b.h - 2}, std::max(r - 1, 0), fill ? fill : Panel);
    }

    void shadow(Box b, int radius) {
        // Several very light layers approximate a soft shadow without a per-frame blur.
        for (int i = 4; i >= 1; --i) {
            const int rim = 4 * i;
            round({b.x - rim, b.y + 8 - rim, b.w + 2 * rim, b.h + 2 * rim},
                  radius + rim, tone(hex(0x2470ca), hex(0x03070c)), static_cast<unsigned>(7 - i));
        }
    }

    void stroke(float ax, float ay, float bx, float by, float weight, Pixel color) {
        const float dx = bx - ax, dy = by - ay, len = dx * dx + dy * dy, r = weight / 2.f;
        const int x0 = static_cast<int>(std::floor(std::min(ax, bx) - r - 1.f));
        const int y0 = static_cast<int>(std::floor(std::min(ay, by) - r - 1.f));
        const int x1 = static_cast<int>(std::ceil(std::max(ax, bx) + r + 1.f));
        const int y1 = static_cast<int>(std::ceil(std::max(ay, by) + r + 1.f));
        for (int y = y0; y < y1; ++y)
            for (int x = x0; x < x1; ++x) {
                const float u = x + .5f - ax, v = y + .5f - ay;
                const float along = len ? std::clamp((u * dx + v * dy) / len, 0.f, 1.f) : 0.f;
                const float ex = u - along * dx, ey = v - along * dy;
                const float coverage = std::clamp(r + .5f - std::sqrt(ex * ex + ey * ey), 0.f, 1.f);
                pixel(x, y, color, static_cast<unsigned>(coverage * 255.f));
            }
    }

    void mark(int x, int y, float scale = 1.f) {
        for (const auto& p : QuarkMark) {
            float px = p.ax, py = p.ay;
            for (int i = 1; i <= 12; ++i) {
                const float t = i / 12.f, s = 1.f - t;
                const float qx = s*s*s*p.ax + 3.f*s*s*t*p.bx + 3.f*s*t*t*p.cx + t*t*t*p.dx;
                const float qy = s*s*s*p.ay + 3.f*s*s*t*p.by + 3.f*s*t*t*p.cy + t*t*t*p.dy;
                stroke(x + px * scale, y + py * scale, x + qx * scale, y + qy * scale, 3.2f * scale,
                       blend(hex(p.start), hex(p.end), i * 255 / 12));
                px = qx; py = qy;
            }
        }
    }

    void icon(Icon what, int x, int y, int size, Pixel ink) {
        const float scale = size / 24.f;
        auto pen = [&](float a, float b, float c, float d, float weight = 1.7f) {
            stroke(x + a * scale, y + b * scale, x + c * scale, y + d * scale, weight * scale, ink);
        };
        auto box = [&](float a, float b, float c, float d) {
            pen(a + 1, b, c - 1, b); pen(c, b + 1, c, d - 1); pen(c - 1, d, a + 1, d);
            pen(a, d - 1, a, b + 1); pen(a, b + 1, a + 1, b); pen(c - 1, b, c, b + 1);
            pen(c, d - 1, c - 1, d); pen(a + 1, d, a, d - 1);
        };
        switch (what) {
        case Icon::Phone:
            box(6, 2, 18, 22); pen(10, 18.5f, 14, 18.5f); break;
        case Icon::Pad:
            box(2, 6, 22, 18); pen(5, 12, 11, 12); pen(8, 9, 8, 15);
            pen(15, 10.5f, 15, 10.5f, 2.6f); pen(18, 13, 18, 13, 2.6f); break;
        case Icon::Download:
            pen(12, 3, 12, 14); pen(7.5f, 10, 12, 14.5f); pen(12, 14.5f, 16.5f, 10);
            pen(3, 14, 3, 20); pen(3, 20, 21, 20); pen(21, 20, 21, 14); break;
        case Icon::Scan:
            pen(3, 8, 3, 3); pen(3, 3, 8, 3); pen(16, 3, 21, 3); pen(21, 3, 21, 8);
            pen(21, 16, 21, 21); pen(21, 21, 16, 21); pen(8, 21, 3, 21); pen(3, 21, 3, 16);
            pen(6, 12, 18, 12); break;
        case Icon::Files:
            box(3, 6, 21, 20); pen(3, 6, 5, 4); pen(5, 4, 11, 4);
            pen(11, 4, 13, 6); pen(7, 13, 17, 13); break;
        case Icon::Exit:
            pen(11, 4, 4, 4); pen(4, 4, 4, 20); pen(4, 20, 11, 20);
            pen(9, 12, 21, 12); pen(17, 8, 21, 12); pen(21, 12, 17, 16); break;
        case Icon::Chevron:
            pen(9, 5, 15, 12); pen(15, 12, 9, 19); break;
        case Icon::Shield:
            pen(12, 3, 20, 6); pen(20, 6, 19, 14); pen(19, 14, 12, 21);
            pen(12, 21, 5, 14); pen(5, 14, 4, 6); pen(4, 6, 12, 3);
            pen(8.5f, 12, 11, 14.5f); pen(11, 14.5f, 16, 9.5f); break;
        case Icon::Person: {
            constexpr int segments = 12;
            for (int i = 0; i < segments; ++i) {
                const float a = 6.2831853f * i / segments, b = 6.2831853f * (i + 1) / segments;
                pen(12 + 4 * std::cos(a), 7 + 4 * std::sin(a), 12 + 4 * std::cos(b), 7 + 4 * std::sin(b));
            }
            pen(4, 21, 5, 16); pen(5, 16, 9, 14); pen(9, 14, 15, 14);
            pen(15, 14, 19, 16); pen(19, 16, 20, 21); pen(20, 21, 4, 21);
            break;
        }
        case Icon::Lock:
            box(4, 10, 20, 21); pen(8, 10, 8, 6); pen(8, 6, 10, 3); pen(10, 3, 14, 3);
            pen(14, 3, 16, 6); pen(16, 6, 16, 10); pen(12, 15, 12, 17, 2.f); break;
        }
    }

    void button(Box b, std::string_view key, std::string_view caption, KeyStyle style = KeyStyle::Main) {
        const bool primary = style == KeyStyle::Main, disabled = style == KeyStyle::Disabled;
        const Pixel ink = primary ? White : disabled ? Muted : Sub;
        if (primary) round(b, 9, Primary);
        else outline(b, 9, disabled ? Ground : Panel);
        const int keyWidth = key.empty() ? 0 : 31;
        const int em = b.h >= 46 ? 19 : 16;
        const int label = measure(caption, em);
        const int first = std::max(b.x + 8, b.middle() - (keyWidth + label) / 2);
        if (!key.empty()) {
            const Box cap{first, b.y + (b.h - 21) / 2, 21, 21};
            round(cap, 6, primary ? tone(hex(0x3670ff), hex(0x1c4bbb)) :
                                disabled ? tone(hex(0xe9edf4), Border) : Ground);
            centered(cap, cap.y + 16, key, 14, ink, 1);
        }
        text(first + keyWidth, b.y + (b.h + em * 2 / 3) / 2, caption, em, ink,
             b.right() - first - keyWidth - 8, primary ? 1 : 0);
    }

    int keyHint(int x, int y, std::string_view key, std::string_view caption) {
        const int keySize = measure(key, 14) + 15;
        const Box b{x, y, std::max(24, keySize), 24};
        outline(b, 6, Panel, tone(hex(0xd9e2ef), Border));
        centered(b, y + 17, key, 14, Sub, 1);
        const int left = b.right() + 8;
        text(left, y + 18, caption, 16, Sub);
        return left + measure(caption, 16) + 24;
    }

    void brand(bool onHero) {
        if (!onHero) {
            round({0, 0, Width, 67}, 0, Panel);
            line(0, 66, Width, Border);
        }
        const int left = onHero ? 91 : 29;
        const int markY = onHero ? 27 : 18;
        if (theme_ == ThemeMode::Dark) round({left - 4, markY - 3, 45, 39}, 9, hex(BrandTile));
        mark(left, markY);
        text(left + 48, onHero ? 54 : 45, BrandName, 29, Ink, 144, 1);
        const auto edition = "Switch 非官方客户端  ·  " + std::string(Version);
        const int width = measure(edition, 15);
        text((onHero ? 1194 : 1248) - width, onHero ? 52 : 43, edition, 15, Sub, width);
    }

    void footer(const View& v) {
        round({0, FooterY, Width, Height - FooterY}, 0, Panel);
        line(0, FooterY, Width, Border);
        constexpr int y = FooterY + 18;
        int x = 34;
        if (v.modal == Modal::PlaybackDiag) {
            x = keyHint(x, y, "X", "切换下次播放策略");
            keyHint(x, y, "B", "关闭诊断");
        } else if (v.modal == Modal::VideoOptions) {
            x = keyHint(x, y, "方向键", "选择");
            x = keyHint(x, y, "A", "应用");
            keyHint(x, y, "B", "关闭");
        } else if (v.screen == Screen::Video) {
            const auto* status = v.playback;
            if (status && status->loaded && !status->ended && !status->error && !v.cancelling) {
                x = keyHint(x, y, "A", status->paused ? "继续" : "暂停");
                if (status->seekable) {
                    x = keyHint(x, y, "← →", "进退 10 秒");
                    x = keyHint(x, y, "L / R", "进退 60 秒");
                }
                x = keyHint(x, y, "X", "全屏");
                x = keyHint(x, y, "Y", "设置");
            }
            x = keyHint(x, y, "B", "返回网盘");
            keyHint(x, y, "−", "诊断");
        } else if (v.screen == Screen::Preview) {
            if (v.mediaKind == PreviewKind::Text && v.preview && v.preview->lines.size() > TextRows) {
                x = keyHint(x, y, "↑ ↓", "滚动");
                x = keyHint(x, y, "L / R", "翻页");
            }
            keyHint(x, y, "B", "返回网盘");
        } else if (v.modal == Modal::FileActions) {
            const auto* picked = selection(v);
            x = keyHint(x, y, "A", picked && previewKind(*picked) == PreviewKind::Video ? "在线播放" : "预览");
            x = keyHint(x, y, "X", "下载到 SD 卡");
            keyHint(x, y, "B", "返回");
        } else if (v.modal == Modal::Save) {
            x = keyHint(x, y, "A", "开始下载");
            keyHint(x, y, "B", "返回");
        } else if (v.modal == Modal::Logout || v.modal == Modal::DiscardSaved || v.modal == Modal::ExitConfirm) {
            x = keyHint(x, y, "A", "确认");
            keyHint(x, y, "B", "返回");
        } else if (v.modal == Modal::Remember) {
            x = keyHint(x, y, "A", "记住登录");
            keyHint(x, y, "B", "仅本次");
        } else if (v.working) keyHint(x, y, "B", "取消");
        else if (v.screen == Screen::Files) {
            x = keyHint(x, y, "↑ ↓", "选择");
            x = keyHint(x, y, "A", "打开 / 下载");
            x = keyHint(x, y, "B", "上一级");
            x = keyHint(x, y, "L / R", "翻页");
            x = keyHint(x, y, "X", "刷新");
            x = keyHint(x, y, "ZR", "个人信息");
            keyHint(x, y, "Y", "退出登录");
        } else if (v.screen == Screen::Profile) {
            x = keyHint(x, y, "ZL", "网盘");
            x = keyHint(x, y, "A", "刷新个人信息");
            if (!v.automaticLogin) x = keyHint(x, y, "X", v.vaultPresent ? "更改解锁密码" : "记住登录");
            keyHint(x, y, "Y", "退出登录");
        } else if ((v.ready || v.automaticLogin) && v.vaultPresent) {
            if (v.ready) x = keyHint(x, y, "A", v.automaticLogin ? "重新验证" : "解锁本机登录");
            keyHint(x, y, "X", v.automaticLogin ? "退出本机登录" : "重新扫码");
        } else if (v.ready) keyHint(x, y, "A", "获取登录二维码");
        keyHint(Width - 131, y, "+", "退出应用");
    }

    void qr(const QrImage& code) {
        if (!code.active()) return;
        const int width = qrcodegen_getSize(code.data.data());
        if (width <= 0) return;
        const int scale = ScanArea.w / (width + 8);
        if (scale < 3) return;
        const int span = (width + 8) * scale;
        const int x = ScanArea.middle() - span / 2, y = ScanArea.y + (ScanArea.h - span) / 2;
        round({x, y, span, span}, 0, White);
        for (int j = 0; j < width; ++j)
            for (int i = 0; i < width; ++i)
                if (qrcodegen_getModule(code.data.data(), i, j))
                    round({x + (i + 4) * scale, y + (j + 4) * scale, scale, scale}, 0, hex(0x080b11));
    }

    void feature(Box box, Icon image, std::string_view caption) {
        round(box, 12, Panel, 238);
        icon(image, box.x + 19, box.y + 16, 24, Blue);
        text(box.x + 52, box.y + 35, caption, 18, Ink, box.w - 59);
    }

    void welcome(const View& v) {
        text(112, 249, BrandName, 57, Ink, 600, 2);
        text(113, 306, "随身网盘，一键保存到 SD 卡", 35, Ink, 629);
        feature({112, 407, 154, 56}, Icon::Phone, "手机扫码");
        feature({284, 407, 154, 56}, Icon::Pad, "手柄浏览");
        feature({456, 407, 180, 56}, Icon::Download, "下载到 SD 卡");
        icon(Icon::Shield, 111, 503, 20, Muted);
        text(139, 519, "Switch 直连网盘，无需电脑桥接", 16, Sub, 610);

        shadow(Login, 23);
        round(Login, 23, tone(hex(0xfdfefe), Panel), theme_ == ThemeMode::Dark ? 255 : 231);
        const bool locked = v.vaultPresent && v.screen == Screen::Welcome;
        centered(Login, 157, locked ? (v.automaticLogin ? "检查本机登录" : "解锁本机登录") : "扫码登录", 26, Ink, 1);
        centered(Login, 187, locked ? (v.automaticLogin ? "联网验证已保存的会话，无需密码" :
            "用本机解锁密码恢复，不用手机扫码") : "用手机夸克扫一扫，并在手机上确认", 17, Sub);
        const bool available = v.screen == Screen::Scan && v.qr.active() && v.seconds > 0 && !v.cancelling;
        if (available) {
            round({ScanArea.x - 2, ScanArea.y - 2, ScanArea.w + 4, ScanArea.h + 4}, 14, White);
            qr(v.qr);
            const auto remaining = "二维码有效期  " + std::to_string(v.seconds) + " 秒";
            centered(Login, 554, remaining, 17, v.seconds < 30 ? Warning : Blue);
            if (!v.notice.empty()) text(112, 556, v.notice, 16, Warning, 650);
            return;
        }

        constexpr Box emblem{Login.middle() - 48, 227, 96, 96};
        round(emblem, 48, tone(hex(0xe8f2ff), SoftBlue));
        icon(locked ? Icon::Lock : Icon::Scan, emblem.x + 24, emblem.y + 24, 48, Blue);
        const bool active = v.working;
        std::string_view helper = locked ? "登录记录已在 SD 卡加密保存" : "打开手机夸克，准备扫码";
        if (v.cancelling) helper = "正在取消登录…";
        else if (!v.busyLabel.empty()) helper = v.busyLabel;
        else if (v.screen == Screen::Verify) helper = "正在确认登录并读取网盘…";
        else if (v.screen == Screen::Scan) helper = v.seconds > 0 ? "正在等待扫码结果…" : "二维码已到期…";
        else if (active) helper = "正在获取登录二维码…";
        else if (!v.ready) helper = "本机组件未就绪";
        centered(Login, 371, helper, 18, Sub);
        button(LoginPrimary, active || !v.ready ? "" : "A",
               active ? (v.cancelling ? "正在取消" : "等待登录") : !v.ready ? "暂时无法登录" :
               locked ? (v.automaticLogin ? "重新验证会话" : "输入本机密码") : "获取登录二维码",
               active || !v.ready ? KeyStyle::Disabled : KeyStyle::Main);
        if (locked && !active) button(LoginAlternate, "X", v.automaticLogin ? "退出本机登录" : "重新扫码", KeyStyle::Secondary);
        else line(Login.x + 31, 510, Login.w - 62, tone(hex(0xdfe7f0), Border));
        const Box message{Login.x + 31, 526, Login.w - 62, 50};
        if (v.notice.empty()) centered(message, 555, locked ? "云端会话到期后仍需扫码" :
            v.automaticLogin ? "扫码后自动保存会话" : "扫码后可选择是否记住登录", 15, Muted);
        else twoLines(message, 552, v.notice, 16, v.success ? Success : Warning);
    }

    const Entry* selection(const View& v) const {
        return v.page && v.cursor < v.page->entries.size() ? &v.page->entries[v.cursor] : nullptr;
    }

    void fileIcon(int x, int y, const FileAppearance& kind) {
        const auto color = hex(kind.color), fill = hex(kind.fill);
        if (kind.drawing == FileArt::Folder) {
            round({x, y, 13, 9}, 3, color);
            round({x, y + 4, 31, 23}, 4, color);
            round({x, y + 8, 31, 19}, 4, fill);
            return;
        }
        round({x + 3, y, 24, 29}, 4, fill);
        auto pen = [&](int a, int b, int c, int d, float weight = 1.8f) {
            stroke(x + a, y + b, x + c, y + d, weight, color);
        };
        switch (kind.drawing) {
        case FileArt::Picture:
            round({x + 17, y + 7, 4, 4}, 2, color);
            pen(7, 20, 13, 13); pen(13, 13, 17, 17); pen(17, 17, 19, 15); pen(19, 15, 23, 20);
            break;
        case FileArt::Video:
            pen(12, 9, 12, 20); pen(12, 20, 21, 14); pen(21, 14, 12, 9);
            break;
        case FileArt::Audio:
            pen(16, 8, 16, 19); pen(16, 8, 21, 11);
            round({x + 10, y + 17, 7, 5}, 3, color);
            break;
        case FileArt::Stamp:
            if (kind.stamp[0]) centered({x + 3, y, 24, 29}, y + 19, kind.stamp, 10, color, 1);
            else {
                round({x + 8, y + 10, 14, 2}, 1, color);
                round({x + 8, y + 16, 10, 2}, 1, color);
            }
            break;
        case FileArt::Folder:
            break;
        }
    }

    void rail(const View& v) {
        round({0, 67, Rail, FooterY - 67}, 0, Sidebar);
        round({Rail - 1, 67, 1, FooterY - 67}, 0, Border);
        const bool personal = v.screen == Screen::Profile;
        round(personal ? ProfileTab : FilesTab, 12, SoftBlue);
        icon(Icon::Files, 26, 113, 26, personal ? Muted : Blue);
        centered({0, 137, Rail, 26}, 155, "网盘", 15, personal ? Muted : Blue, 1);
        icon(Icon::Person, 26, 189, 26, personal ? Blue : Muted);
        centered({0, 216, Rail, 25}, 234, "个人信息", 12, personal ? Blue : Muted, 1);
        icon(Icon::Exit, 27, 579, 24, Sub);
        centered({0, 606, Rail, 33}, 623, "Y 退出", 14, Sub);
    }

    void files(const View& v) {
        rail(v);
        text(108, 121, v.folder.empty() ? "全部文件" : v.folder, 29, Ink, 680, 1);
        round({108, 145, 617, 36}, 8, Ground);
        text(124, 169, v.breadcrumb.empty() ? "我的网盘" : v.breadcrumb, 16, Sub, 587);
        if (v.depth > 1) text(750, 169, "B 返回上一级", 15, Muted, 156);
        const auto* chosen = selection(v);
        button(FileDiag, "−", "播放诊断", v.working ? KeyStyle::Disabled : KeyStyle::Secondary);
        button(Refresh, "X", "刷新", v.working ? KeyStyle::Disabled : KeyStyle::Secondary);
        button(FileOpen, "A", chosen && (chosen->folder || previewKind(*chosen) != PreviewKind::None)
                   ? "打开" : "下载",
               chosen && !v.working ? KeyStyle::Main : KeyStyle::Disabled);

        line(108, 194, 1138, Border);
        text(157, 222, "文件名", 16, Sub, 550, 1);
        text(876, 222, "大小", 16, Sub, 120, 1);
        text(1021, 222, "文件类型", 16, Sub, 170, 1);
        line(108, 234, 1138, Border);
        constexpr int startY = RowsY, row = RowHeight;
        if (v.page && !v.page->entries.empty()) {
            const auto& files = v.page->entries;
            for (std::size_t i = v.top; i < files.size() && i - v.top < Visible; ++i) {
                const auto& item = files[i];
                const auto type = fileAppearance(item);
                const int y = startY + static_cast<int>(i - v.top) * row;
                const bool focus = i == v.cursor;
                if (focus) {
                    outline({108, y, 1137, 46}, 8, SoftBlue, LineBlue);
                    round({109, y + 9, 3, 28}, 1, Blue);
                } else line(110, y + 47, 1133, tone(hex(0xf1f4f8), Border));
                fileIcon(120, y + 9, type);
                text(166, y + 30, item.name, 20, Ink, 673, focus ? 1 : 0);
                text(876, y + 29, item.size && !item.folder ? cloud::humanSize(*item.size) : "—", 16, Sub, 130);
                text(1021, y + 29, type.label, 16, Muted, 128);
                if (focus && item.folder) icon(Icon::Chevron, 1204, y + 12, 20, Blue);
            }
            if (files.size() > Visible) {
                constexpr int railH = row * Visible - 6;
                const int thumb = std::max(23, railH * Visible / static_cast<int>(files.size()));
                const int travel = (railH - thumb) * static_cast<int>(v.top) /
                                   static_cast<int>(files.size() - Visible);
                round({1252, startY, 4, railH}, 2, Ground);
                round({1252, startY + travel, 4, thumb}, 2, tone(hex(0xc6d0e3), LineBlue));
            }
        } else {
            constexpr Box body{108, 242, 1138, 350};
            round({body.middle() - 37, 330, 74, 74}, 22, SoftBlue);
            icon(Icon::Files, body.middle() - 19, 348, 38, Blue);
            centered(body, 441, v.working ? "正在读取目录…" : "此文件夹为空", 21, Sub);
        }

        line(108, 599, 1138, Border);
        if (v.working && v.modal == Modal::None)
            text(109, 635, v.cancelling ? "正在取消…" : v.busyLabel.empty() ? "正在读取文件…" : v.busyLabel, 17, Blue, 729);
        else if (!v.notice.empty())
            text(109, 635, v.notice, 16, v.success ? Success : Warning, 729);
        else if (v.page && v.page->total)
            text(109, 635, "共 " + std::to_string(*v.page->total) + " 项", 16, Muted);
        else text(109, 635, "仅显示当前账号的网盘文件", 16, Muted);

        if (v.page) {
            button(Previous, "L", "上一页",
                   v.page->number > 1 && !v.working ? KeyStyle::Secondary : KeyStyle::Disabled);
            centered({1057, 610, 81, 36}, 634, "第 " + std::to_string(v.page->number) + " 页", 16, Sub);
            button(Next, "R", "下一页",
                   v.page->hasNext && !v.working ? KeyStyle::Secondary : KeyStyle::Disabled);
        }
    }

    void personal(const View& v) {
        rail(v);
        text(108, 126, "个人信息", 29, Ink, 680, 1);
        button(ProfileRefresh, "A", "刷新", v.working ? KeyStyle::Disabled : KeyStyle::Secondary);
        round({106, 152, 1137, 468}, 16, Ground);
        outline({129, 174, 705, 405}, 15);
        outline({854, 174, 366, 435}, 15);
        round({159, 203, 68, 68}, 20, SoftBlue);
        icon(Icon::Person, 173, 217, 40, Blue);
        const auto* p = v.profile;
        text(249, 231, p && !p->nickname.empty() ? p->nickname : "当前夸克账号", 28, Ink, 531, 1);
        const auto account = p && !p->accountTag.empty()
            ? (p->accountTag.rfind("••••", 0) == 0 ? "账号 ID  " : "绑定账号  ") + p->accountTag
            : "已登录夸克网盘账号";
        text(249, 262, account, 17, Muted, 532);
        line(159, 297, 645, Border);
        text(159, 339, "网盘空间", 21, Ink, 318, 1);
        auto usage = p && p->used ? cloud::humanSize(*p->used) : "--";
        usage += " / ";
        usage += p && p->capacity ? cloud::humanSize(*p->capacity) : "--";
        text(159, 379, usage, 18, Sub, 645);
        constexpr Box quota{159, 400, 645, 10};
        round(quota, 5, SoftBlue);
        if (p && p->used && p->capacity && *p->capacity > 0 && *p->used > 0) {
            const auto ratio = std::min(1., static_cast<double>(*p->used) / *p->capacity);
            round({quota.x, quota.y, std::max(4, static_cast<int>(quota.w * ratio)), quota.h}, 5, Blue);
        }
        text(159, 467, "会员状态", 17, Sub, 220);
        std::string memberLine = p && !p->memberTitle.empty() ? p->memberTitle :
                                 p && !p->membership.empty() ? p->membership : "暂未返回";
        if (p && p->memberLevel > 0) memberLine += " · Lv." + std::to_string(p->memberLevel);
        if (p && p->vip88) memberLine += " · 88VIP";
        text(159, 505, memberLine, 22, Ink, 637, 1);
        if (p && !p->memberExpiry.empty()) text(159, 537, p->memberExpiry, 16, Muted, 637);
        text(882, 222, "登录与安全", 23, Ink, 297, 1);
        round({881, 247, 302, 47}, 10, SoftBlue);
        icon(Icon::Lock, 897, 259, 22, Blue);
        text(934, 276, v.automaticLogin ? (v.vaultPresent ? "已启用自动登录" : "登录尚未保存") :
            v.vaultPresent ? "已加密保存登录" : "仅保留本次登录", 18, Blue, 239, 1);
        text(882, 334, "退出应用：保留已保存的登录。", 16, Sub, 310);
        text(882, 370, "退出登录：清除本机登录记录。", 16, Sub, 310);
        text(882, 405, "不会保存视频或预览缓存。", 16, Muted, 310);
        if (v.automaticLogin) text(882, 465, "共享主机或 SD 卡前请先退出登录。", 15, Muted, 320);
        else button(ProfileRemember, "X", v.vaultPresent ? "更改解锁密码" : "记住登录",
               v.working ? KeyStyle::Disabled : KeyStyle::Main);
        button(ProfileLogout, "Y", "退出登录", v.working ? KeyStyle::Disabled : KeyStyle::Secondary);
        if (v.working) text(109, 638, v.cancelling ? "正在取消…" : v.busyLabel, 17, Blue, 880);
        else if (!v.notice.empty()) text(109, 638, v.notice, 17, v.success ? Success : Warning, 885);
        else text(109, 638, "只显示当前登录账号提供的信息", 16, Muted, 885);
    }

    void blit(Box target, const Pixel* source) {
        if (!source || target.x < 0 || target.y < 0 || target.right() > Width || target.bottom() > Height ||
            target.w <= 0 || target.h <= 0) return;
        for (int i = 0; i < target.h; ++i) {
            auto* row = frame.data() + static_cast<std::size_t>(target.y + i) * Width + target.x;
            const auto* pixels = source + static_cast<std::size_t>(i) * target.w;
            std::copy_n(pixels, target.w, row);
        }
    }

    void videoFrame(Box target, VideoFrame source) {
        if (!source.pixels || source.width <= 0 || source.height <= 0 || source.stride < source.width)
            return;
        const bool exact = target.w == source.width && target.h == source.height;
        std::array<int, Width> xmap;
        if (!exact) for (int x = 0; x < target.w; ++x) xmap[x] = x * source.width / target.w;
        for (int y = 0; y < target.h; ++y) {
            auto* row = frame.data() + static_cast<std::size_t>(target.y + y) * Width + target.x;
            const auto* data = source.pixels + static_cast<std::size_t>(exact ? y : y * source.height / target.h) *
                source.stride;
            if (exact) std::transform(data, data + target.w, row, [](Pixel px) { return px | 0xff000000u; });
            else for (int x = 0; x < target.w; ++x) row[x] = data[xmap[x]] | 0xff000000u;
        }
    }

    void mediaTitle(const View& v, std::string_view badge) {
        const int start = 239;
        const int width = measure(badge, 14) + 24;
        round({start, 21, width, 27}, 7, SoftBlue);
        centered({start, 21, width, 27}, 39, badge, 14, Blue, 1);
        text(start + width + 14, 43, v.mediaTitle, 20, Ink, 958 - start - width, 1);
    }

    void preview(const View& v) {
        const auto kind = v.mediaKind;
        mediaTitle(v, kind == PreviewKind::Image ? "图片预览" : kind == PreviewKind::Docx ? "DOCX 正文" :
            kind == PreviewKind::Xlsx ? "XLSX 工作表" : kind == PreviewKind::Pptx ? "PPTX 幻灯片" : "文本预览");
        round({0, 67, Width, FooterY - 67}, 0, Ground);
        const auto* preview = v.preview;
        if (!preview) return;
        if (preview->kind == PreviewKind::Image) {
            const auto& image = preview->image;
            constexpr Box matte{60, 85, 1160, 532};
            outline(matte, 13);
            blit({matte.middle() - image.width / 2, matte.y + (matte.h - image.height) / 2,
                  image.width, image.height}, image.rgba.data());
            text(61, 643, std::to_string(image.originalWidth) + " × " + std::to_string(image.originalHeight),
                 16, Sub, 258);
        } else if (isTextView(preview->kind)) {
            const bool office = isOffice(preview->kind);
            constexpr Box paper{60, 85, 1160, 532};
            outline(paper, 13);
            if (preview->lines.empty()) centered(paper, 353, office ? "此处没有可预览的文字" : "此文件为空", 22, Muted);
            const auto end = std::min(v.textTop + TextRows, preview->lines.size());
            for (std::size_t i = v.textTop; i < end; ++i) {
                const int row = static_cast<int>(i - v.textTop);
                const int y = 120 + row * 23;
                const auto number = std::to_string(i + 1);
                text(135 - measure(number, 14), y, number, 14, Muted);
                text(150, y, preview->lines[i], 19, Ink, 1054);
            }
            if (preview->lines.size() > TextRows) {
                constexpr int bar = 480;
                const int mark = std::max(22, static_cast<int>(bar * TextRows / preview->lines.size()));
                const int travel = static_cast<int>((bar - mark) * v.textTop / (preview->lines.size() - TextRows));
                round({1208, 109, 5, bar}, 2, Ground);
                round({1208, 109 + travel, 5, mark}, 2, tone(hex(0xc6d0e3), LineBlue));
            }
            std::string details = office ? std::to_string(preview->office.request.section + 1) + " / " +
                std::to_string(preview->office.count) + "  ·  " + preview->office.title :
                "UTF-8  ·  第 " + std::to_string(v.textPage) + " 段";
            if (end) details += "  ·  第 " + std::to_string(v.textTop + 1) + "–" + std::to_string(end) + " 行";
            if (v.working) details = v.cancelling ? "正在取消…" : previewLoadLabel(v.previewLoad);
            if (office && preview->truncated) details = "部分内容已截断  ·  " + details;
            text(61, 643, v.previewNotice.empty() ? details : v.previewNotice, 16, Sub, 776);
            if (!v.working) {
                if (office) {
                    const bool slides = kind == PreviewKind::Pptx;
                    if (preview->office.request.section > 0) button(TextPrev, "ZL", slides ? "上一页" : "上张表", KeyStyle::Secondary);
                    if (preview->office.request.section + 1 < preview->office.count)
                        button(TextNext, "ZR", slides ? "下一页" : "下张表", KeyStyle::Secondary);
                } else {
                    if (v.textPrev) button(TextPrev, "ZL", "上一段", KeyStyle::Secondary);
                    if (preview->next) button(TextNext, "ZR", "下一段", KeyStyle::Secondary);
                }
            }
        }
        constexpr std::string_view memory = "仅内存预览 · 不写入 SD 卡";
        text(1220 - measure(memory, 15), 643, memory, 15, Muted);
    }

    void video(const View& v) {
        const bool full = v.fullscreen;
        constexpr Box fill{0, 0, Width, Height};
        const auto area = full ? fill : VideoArea;
        if (!full) {
            mediaTitle(v, "在线播放");
            round({0, 67, Width, FooterY - 67}, 0, Ground);
        }
        round(area, 0, hex(0x142135));
        videoFrame(area, v.video);
        const auto& status = *v.playback;
        const auto notice = playbackNotice(status, v.cancelling);
        if (!notice.text.empty()) {
            const int w = notice.showError ? 610 : 184, h = notice.showError ? 84 : 56;
            const Box bubble{area.middle() - w / 2, area.y + (area.h - h) / 2, w, h};
            round(bubble, 13, Panel);
            centered(bubble, bubble.y + (notice.showError ? 32 : 36), notice.text, 21, Ink, 1);
            if (notice.showError)
                centered({bubble.x + 17, bubble.y, bubble.w - 34, bubble.h}, bubble.y + 62, explain(status.error), 15, Sub);
        }
        if (full && !v.controls) return;
        const bool canPause = status.loaded && !status.ended && !status.error && !v.cancelling;
        const auto seek = full ? SeekFull : SeekWindow;
        if (full) {
            round(FullPanel, 16, hex(0x131e34), 229);
            text(61, 586, v.mediaTitle, 23, White, 860, 1);
            button(FullPause, "A", status.paused ? "继续播放" : "暂停",
                   canPause ? KeyStyle::Main : KeyStyle::Disabled);
            button(FullDiag, "−", "诊断", KeyStyle::Secondary);
            button(FullSettings, "Y", "播放设置", KeyStyle::Secondary);
            button(FullExit, "X", "退出全屏", KeyStyle::Secondary);
            text(239, 658, speedLabel(status.speed) + "  ·  触摸进度条跳转", 17, White, 550);
        } else {
            button(VideoFull, "X", "全屏");
            button(VideoSettings, "Y", "设置", KeyStyle::Secondary);
            button(VideoPause, "A", status.paused ? "继续" : "暂停",
                   canPause ? KeyStyle::Secondary : KeyStyle::Disabled);
            button(VideoBack, "B", "返回", KeyStyle::Secondary);
            button(VideoDiag, "−", "诊断", KeyStyle::Secondary);
            text(1143, 394, "当前倍速", 15, Muted, 112);
            text(1143, 426, speedLabel(status.speed), 24, Ink, 112, 1);
        }
        const auto left = clockLabel(status.position);
        const auto right = status.duration > 0 ? clockLabel(status.duration) : "--:--";
        const Box bar{seek.x, full ? 607 : 640, seek.w, 7};
        text(full ? 61 : VideoArea.x, bar.y + 10, left, 17, full ? White : Sub, 77);
        text((full ? 1216 : VideoArea.right()) - measure(right, 17), bar.y + 10, right, 17, full ? White : Sub, 77);
        round(bar, 4, full ? hex(0x5b6a89) : LineBlue);
        const auto trackX = [&](double seconds) {
            return status.duration > 0 ? static_cast<int>(std::clamp(seconds / status.duration, 0., 1.) * bar.w) : 0;
        };
        if (status.duration > 0) for (std::size_t i = 0; i < status.cached.count; ++i) {
            const auto lo = trackX(status.cached.items[i].start), hi = trackX(status.cached.items[i].end);
            if (hi > lo) round({bar.x + lo, bar.y, hi - lo, bar.h}, 3, full ? hex(0x91b7fe) : hex(0x92b5f9));
        }
        const int filled = trackX(status.position);
        if (filled) round({bar.x, bar.y, filled, bar.h}, 4, Blue);
        if (status.seekable) round({bar.x + filled - 5, bar.y - 2, 11, 11}, 5, Blue);
        const bool dragging = v.scrubFraction.has_value() && status.duration > 0.;
        const auto target = dragging ? std::optional<double>(*v.scrubFraction * status.duration) : status.seekTarget;
        if (target && status.duration > 0) {
            const int x = bar.x + trackX(*target);
            if (dragging) {
                const Box hint{std::clamp(x - 48, bar.x, bar.right() - 96), full ? 507 : 582, 96, 34};
                outline(hint, 8, Panel, LineBlue);
                centered(hint, hint.y + 23, clockLabel(*target), 16, Blue, 1);
            }
            round({x - 4, bar.y - 3, 9, 13}, 4, tone(White, Ink));
            round({x - 2, bar.y - 1, 5, 9}, 2, Blue);
        }
    }

    void dialog(const View& v) {
        for (auto& pixelValue : frame) pixelValue = blend(pixelValue, hex(0x1c2b4e), 79);
        if (v.modal == Modal::VideoOptions) { videoOptions(v); return; }
        if (v.modal == Modal::PlaybackDiag) { playbackDiagnostics(v); return; }
        constexpr Box panel = Dialog;
        shadow(panel, 17);
        round(panel, 17, Panel);
        if (v.modal == Modal::FileActions || v.modal == Modal::MediaOpening) {
            const auto* selected = selection(v);
            const bool stream = selected && previewKind(*selected) == PreviewKind::Video;
            const bool opening = v.modal == Modal::MediaOpening;
            round({364, 211, 47, 47}, 12, SoftBlue);
            icon(Icon::Files, 375, 221, 25, Blue);
            text(426, 245, opening ? (stream ? "准备在线播放" : "正在读取预览") : "打开网盘文件",
                 26, Ink, 476, 1);
            line(363, 275, 554, Border);
            if (selected) {
                fileIcon(363, 303, fileAppearance(*selected));
                text(407, 326, selected->name, 21, Ink, 507, 1);
            }
            text(363, 383, v.cancelling ? "正在取消…" : "播放与预览仅使用内存，不保存到 SD 卡", 18, Sub, 535);
            if (opening) {
                button(LoadingCancel, "B", "取消", KeyStyle::Secondary);
            } else {
                button(ActionBack, "B", "返回", KeyStyle::Secondary);
                button(ActionDownload, "X", "下载到 SD 卡", KeyStyle::Secondary);
                button(ActionPlay, "A", stream ? "在线播放" : "预览");
            }
            return;
        }
        if (v.modal == Modal::Remember || v.modal == Modal::DiscardSaved) {
            const bool remember = v.modal == Modal::Remember;
            const bool forgetAuto = !remember && v.automaticLogin;
            round({364, 211, 47, 47}, 12, SoftBlue);
            icon(Icon::Lock, 375, 222, 25, Blue);
            text(426, 245, remember ? "记住本机登录？" : forgetAuto ? "退出本机登录？" : "重新扫码登录？", 27, Ink, 478, 1);
            line(363, 275, 554, Border);
            text(363, 329, remember ? "设置解锁密码后，下次打开不用扫码。" : "重新扫码前会清除已保存的登录。", 21, Ink, 554);
            text(363, 373, remember ? "只保存加密登录记录，不保存任何播放缓存。" :
                 forgetAuto ? "网络异常可返回重试，不必清除登录。" : "只想恢复原来的账号，请返回并解锁。",
                 17, Sub, 554);
            button(NeutralBack, "B", remember ? "仅本次" : "返回", KeyStyle::Secondary);
            button(Confirm, "A", remember ? "设置密码" : "清除并扫码");
            return;
        }
        const bool logout = v.modal == Modal::Logout, exitApp = v.modal == Modal::ExitConfirm, save = v.modal == Modal::Save;
        round({364, 211, 47, 47}, 12, SoftBlue);
        icon(logout || exitApp ? Icon::Exit : Icon::Download, 375, 222, 25, Blue);
        text(426, 245, exitApp ? "退出应用" : logout ? "退出登录" : save ? "下载文件" : "正在下载", 28, Ink, 478, 1);
        line(363, 275, 554, Border);
        if (exitApp) {
            text(363, 326, "确定要退出云栈吗？", 21, Ink, 554);
            text(363, 368, "已保存的本机登录记录与界面设置会自动保留。", 18, Muted, 554);
            button(NeutralBack, "B", "返回", KeyStyle::Secondary);
            button(Confirm, "A", "确认退出");
            return;
        }
        if (logout) {
            text(363, 326, "退出登录会清除本机保存的登录记录。", 21, Ink, 554);
            text(363, 368, "下次打开网盘时，需要用手机重新扫码。", 18, Muted, 554);
            text(363, 410, "只关闭应用请按 +，不会清除记录。", 18, Blue, 554);
            button(NeutralBack, "B", "返回", KeyStyle::Secondary);
            button(Confirm, "A", "确认退出");
            return;
        }
        if (const auto* selected = selection(v)) {
            fileIcon(363, 301, fileAppearance(*selected));
            text(405, 324, selected->name, 21, Ink, 505, 1);
        }
        if (save) {
            text(363, 379, "保存到 SD 卡", 17, Sub, 554, 1);
            text(363, 409, "switch / QuarkDriveNX / downloads", 17, Muted, 554);
            button(NeutralBack, "B", "返回", KeyStyle::Secondary);
            button(Confirm, "A", "开始下载");
        } else {
            constexpr Box meter{364, 373, 552, 9};
            round(meter, 4, SoftBlue);
            int percent = 0;
            if (v.total && v.done) {
                const auto done = std::min(v.done, v.total);
                percent = static_cast<int>(done * 100 / v.total);
                const int length = static_cast<int>(done * meter.w / v.total);
                round({meter.x, meter.y, std::max(5, length), meter.h}, 4, Blue);
            }
            const auto label = v.cancelling ? "正在取消…" : !v.total ? "正在准备下载…"
                                  : cloud::humanSize(v.done) + " / " + cloud::humanSize(v.total);
            text(364, 420, label, 18, Sub, 456);
            if (v.total) {
                const auto p = std::to_string(percent) + "%";
                text(meter.right() - measure(p, 19), 420, p, 19, Blue);
            }
            button(Confirm, "B", "取消下载",
                   v.cancelling ? KeyStyle::Disabled : KeyStyle::Secondary);
        }
    }

    void videoOptions(const View& v) {
        shadow(Options, 19);
        round(Options, 19, Panel);
        text(294, 173, "播放设置", 30, Ink, 565, 1);
        const auto option = [&](Box b, std::string_view label, bool selected, bool focus) {
            outline(b, 9, selected ? SoftBlue : Panel, focus ? Blue : Border);
            centered(b, b.y + 30, label, 18, selected || focus ? Blue : Sub, selected ? 1 : 0);
            if (focus) round({b.x + 10, b.bottom() - 4, b.w - 20, 2}, 1, Blue);
        };
        text(294, 230, "播放倍速", 20, Ink, 420, 1);
        for (std::size_t i = 0; i < PlaybackSpeeds.size(); ++i)
            option(speedBox(static_cast<int>(i)), speedLabel(PlaybackSpeeds[i]), static_cast<int>(i) == v.speedChoice,
                   v.optionRow == 0 && v.optionIndex == static_cast<int>(i));
        text(294, 350, "本机显示清晰度", 20, Ink, 420, 1);
        constexpr std::array<const char*, 3> styles{"自动适配", "720p 显示", "480p 显示"};
        for (int i = 0; i < 3; ++i)
            option(qualityBox(i), styles[static_cast<std::size_t>(i)], i == static_cast<int>(v.quality),
                   v.optionRow == 1 && v.optionIndex == i);
        std::string source = "网盘来源：原文件";
        if (v.playback && v.playback->sourceWidth && v.playback->sourceHeight)
            source += "  ·  " + std::to_string(v.playback->sourceWidth) + " × " + std::to_string(v.playback->sourceHeight);
        text(294, 457, source, 17, Sub, 690);
        text(294, 489, "显示选项只改变 Switch 本机画面，不改变网盘码率或用量。", 16, Muted, 690);
        button(OptionsDiag, "−", "播放诊断", KeyStyle::Secondary);
        button(OptionsClose, "B", "关闭", KeyStyle::Secondary);
    }

    void playbackDiagnostics(const View& v) {
        const auto& d = v.report;
        const auto& io = d.io;
        const auto some = v.reportAvailable;
        const auto valid = [&](std::string value) -> std::string { return some ? value : "—"; };
        const auto timing = [&](Tick us) -> std::string { return us ? ms(us) : "—"; };
        const auto counts = [](std::optional<std::uint64_t> n) -> std::string {
            return n ? std::to_string(*n) : "—";
        };
        shadow(Diagnostics, 19);
        round(Diagnostics, 19, Panel);
        text(222, 131, "播放诊断", 28, Ink, 420, 1);
        text(782, 129, "仅内存 · 不记录账号和地址", 15, Muted, 286);
        outline({221, 151, 400, 76}, 11, SoftBlue, LineBlue);
        text(238, 180, "点击到首帧", 16, Blue, 220, 1);
        text(238, 209, ms(d.firstFrameUs), 24, Ink, 213, 1);
        text(408, 202, some ? modeName(d.mode) : "尚无播放样本", 17, Sub, 196);
        outline({644, 151, 412, 76}, 11, Ground);
        text(661, 180, "播放中再缓冲", 16, Ink, 220, 1);
        text(661, 209, valid(std::to_string(d.rebufferCount) + " 次 / " +
            decimal(d.rebufferUs / 1'000'000.) + " 秒"), 21, Ink, 290, 1);
        const auto liveTime = d.playingUs + d.rebufferUs;
        if (liveTime) text(954, 204, decimal(100. * d.rebufferUs / liveTime) + "%", 17, Sub, 88);
        text(222, 257, "首帧与跳转", 19, Ink, 388, 1);
        text(644, 257, "网络与音画", 19, Ink, 412, 1);
        line(222, 269, 399, Border);
        line(644, 269, 412, Border);
        const auto row = [&](int x, int y, int width, std::string_view label, std::string value) {
            text(x, y, label, 15, Muted, 173);
            const int valueWidth = std::min(measure(value, 15), width - 174);
            text(x + width - valueWidth, y, value, 15, Sub, valueWidth + 1);
        };
        row(222, 294, 399, "授权 / 首块", ms(io.authorizationUs) + " / " + ms(io.prefixUs));
        row(222, 325, 399, "首块数据 / 首字节", io.prefixBytes ? cloud::humanSize(io.prefixBytes) + " / " +
            timing(io.firstData.firstByte) : "—");
        row(222, 356, 399, "载入 / 首帧渲染", ms(d.loadedUs) + " / " + ms(d.firstRenderedUs));
        const auto where = d.lastSeekPosition ? clockLabel(*d.lastSeekPosition) + (d.lastSeekExact ? "" : " 关键帧") : "—";
        row(222, 387, 399, "最近跳转 / 落点", ms(d.latestSeekUs) + " / " + where);
        row(222, 418, 399, "跳转输入 / 实发", valid(std::to_string(d.seekInputs) + " / " + std::to_string(d.seekCommands)));
        row(222, 449, 399, "渲染 / 合成 / 提交均值", averageMs(d.render) + " / " + averageMs(d.compose) + " / " + averageMs(d.present));
        row(222, 480, 399, "退出返回 / 手动暂停", ms(d.exitUs) + " / " + valid(std::to_string(d.manualPauses) + " 次"));
        row(644, 294, 412, "可播缓存估计", d.cacheSeconds ? decimal(*d.cacheSeconds) + " 秒" : "—");
        row(644, 325, 412, "区间成功 / 失败 / 重定向", valid(std::to_string(io.accepted) + " / " +
            std::to_string(io.failed) + " / " + std::to_string(io.redirected)));
        row(644, 356, 412, "已校验 / 近段重复", valid(cloud::humanSize(io.verifiedBytes) + " / " + cloud::humanSize(io.duplicateBytes)));
        row(644, 387, 412, "复用 / 新建连接", valid(std::to_string(io.reused) + " / " + std::to_string(io.connected)));
        row(644, 418, 412, "末次 DNS / TCP / TLS", timing(io.last.dns) + " / " + timing(io.last.tcp) + " / " + timing(io.last.tls));
        row(644, 449, 412, "缺页等待 / HTTP", valid(std::to_string(io.misses) + " 次 · " + ms(io.missTime) +
            " / " + (io.lastStatus ? std::to_string(io.lastStatus) : "—")));
        row(644, 480, 412, "解码 / 输出丢帧 · 音画差", counts(d.decoderDrops) + " / " + counts(d.outputDrops) + " · " +
            (d.avSync ? decimal(*d.avSync * 1000.) + " ms" : "—"));
        row(222, 511, 399, "成功请求平均速率", io.acceptTime ?
            decimal(8. * io.verifiedBytes / io.acceptTime) + " Mbps" : "—");
        row(644, 511, 412, "末次首字节 / 总耗时", timing(io.last.firstByte) + " / " + timing(io.last.elapsed));
        line(222, 527, 834, Border);
        text(222, 550, "对比同一视频、倍速和网络；切换策略后需重新打开视频。", 16, Muted, 822);
        text(222, 602, v.screen == Screen::Video ? "本次播放不受策略切换影响" : "启动新视频后可再次查看本面板", 16, Sub, 400);
        button(DiagMode, "X", std::string("下次：") + modeName(v.nextMode));
        button(DiagClose, "B", "关闭", KeyStyle::Secondary);
    }

    const std::vector<Pixel>& draw(const View& v, ThemeMode theme) {
        if (theme_ != theme) {
            theme_ = theme;
            static_cast<RasterPalette&>(*this) = rasterPalette(theme);
            sky.clear();
        }
        if (cache.size() > 1200) cache.clear();
        const bool landing = v.screen != Screen::Files && v.screen != Screen::Recent &&
                             v.screen != Screen::Profile &&
                             v.screen != Screen::Video && v.screen != Screen::Preview;
        const bool full = v.screen == Screen::Video && v.fullscreen;
        if (landing) {
            if (sky.empty()) sky = heroBackground(theme_);
            frame = sky;
        } else std::fill(frame.begin(), frame.end(), Panel);
        if (!full) brand(landing);
        if (landing) welcome(v);
        else if (v.screen == Screen::Profile) personal(v);
        else if (v.screen == Screen::Preview) preview(v);
        else if (v.screen == Screen::Video && v.playback) video(v);
        else files(v);
        if (v.modal != Modal::None) dialog(v);
        if (!full) footer(v);
        return frame;
    }
};

Renderer::Renderer() : impl_(std::make_unique<Impl>()) {}
Renderer::~Renderer() = default;
bool Renderer::fonts(const void* latin, std::size_t ls, const void* cjk, std::size_t cs) {
    impl_->hasLatin = loadFont(impl_->latin, latin, ls);
    impl_->hasCjk = loadFont(impl_->cjk, cjk, cs);
    impl_->cache.clear();
    return impl_->hasLatin || impl_->hasCjk;
}
const std::vector<std::uint32_t>& Renderer::draw(const View& view, ThemeMode theme) { return impl_->draw(view, theme); }

}
