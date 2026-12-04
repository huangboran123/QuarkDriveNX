#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "util.hpp"

namespace qdnx {

inline std::string singleLineText(std::string_view input) {
    std::string text;
    text.reserve(input.size());
    while (!input.empty()) {
        const auto r = cloud::utf8(input);
        if (r.value < 0x20 || (r.value >= 0x7f && r.value <= 0x9f) || r.value == 0x2028 || r.value == 0x2029)
            text += ' ';
        else if (r.value == 0xfffd && r.length == 1)
            text += "�";
        else
            text.append(input.data(), r.length);
        input.remove_prefix(r.length);
    }
    return text;
}

namespace detail {
inline bool regionalIndicator(int cp) { return cp >= 0x1f1e6 && cp <= 0x1f1ff; }

// Keep common combining marks, variation selectors, and emoji modifiers with their base.
inline bool continuesLabelCluster(int cp) {
    return cp == 0x200c || cp == 0x200d || (cp >= 0x0300 && cp <= 0x036f) ||
           (cp >= 0x1ab0 && cp <= 0x1aff) || (cp >= 0x1dc0 && cp <= 0x1dff) ||
           (cp >= 0x20d0 && cp <= 0x20ff) || (cp >= 0xfe00 && cp <= 0xfe0f) ||
           (cp >= 0xfe20 && cp <= 0xfe2f) || (cp >= 0x1f3fb && cp <= 0x1f3ff) ||
           (cp >= 0xe0020 && cp <= 0xe007f) || (cp >= 0xe0100 && cp <= 0xe01ef);
}

inline std::vector<std::size_t> labelEnds(std::string_view text, bool keepClusters = true) {
    std::vector<std::size_t> ends{0};
    std::size_t offset = 0;
    int previous = 0;
    unsigned regional = 0;
    while (offset < text.size()) {
        const auto r = cloud::utf8(text.substr(offset));
        offset += r.length;
        const bool isRegional = detail::regionalIndicator(r.value);
        const bool joined = detail::continuesLabelCluster(r.value) || previous == 0x200d ||
                            (isRegional && regional % 2u != 0);
        if (keepClusters && joined && ends.size() > 1) ends.back() = offset;
        else ends.push_back(offset);
        previous = r.value;
        regional = isRegional ? regional + 1 : 0;
    }
    return ends;
}
}

// The caller measures with the same font and size used for drawing. Only the display copy changes.
template<class Measure>
std::string ellipsizeLine(std::string_view raw, float width, Measure measure) {
    if (!(width > 0)) return {};
    auto text = singleLineText(raw);
    if (text.empty() || measure(text) <= width) return text;
    constexpr std::string_view more = "…";
    if (!(measure(more) <= width)) return {};
    const auto ends = detail::labelEnds(text);

    std::string candidate;
    candidate.reserve(text.size() + more.size());
    const auto assemble = [&](std::size_t prefix) {
        candidate.assign(text.data(), ends[prefix]);
        candidate.append(more.data(), more.size());
    };
    std::size_t low = 0, high = ends.size() - 1;
    while (low < high) {
        const auto mid = low + (high - low + 1) / 2;
        assemble(mid);
        if (measure(candidate) <= width) low = mid;
        else high = mid - 1;
    }
    assemble(low);
    return candidate;
}

// File names may have no spaces. Break at measured character boundaries, without
// trimming or adding ellipses, so joining the rows recovers the display string.
template<class Measure>
std::vector<std::string> wrapLabel(std::string_view raw, float width, Measure measure) {
    if (!(width > 0)) return {};
    const auto text = singleLineText(raw);
    const std::string_view view{text};
    auto ends = detail::labelEnds(view);
    std::vector<std::string> rows;
    for (std::size_t first = 0; first + 1 < ends.size();) {
        const auto start = ends[first];
        const auto range = [&](std::size_t end) { return view.substr(start, ends[end] - start); };
        if (measure(range(first + 1)) > width) {
            // A single unusually wide joined cluster may exceed the whole line.
            auto scalars = detail::labelEnds(range(first + 1), false);
            if (scalars.size() > 2) {
                for (auto& end : scalars) end += start;
                ends.insert(ends.begin() + first + 1, scalars.begin() + 1, scalars.end() - 1);
                continue;
            }
        }
        std::size_t low = first + 1, high = ends.size() - 1;
        while (low < high) {
            const auto mid = low + (high - low + 1) / 2;
            if (measure(range(mid)) <= width) low = mid;
            else high = mid - 1;
        }
        rows.emplace_back(range(low));
        first = low;
    }
    return rows;
}

}
