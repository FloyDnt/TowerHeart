#include "window_view.hpp"

#include <algorithm>
#include <cstdlib>
#include <string_view>

namespace th::app {

namespace {

/// Where a span lies in the design space: a span of no size is a point, the
/// middle of a box of the size the view gives it.
void spread(const ui::Span& span, i32 origin, i32& start, i32& size)
{
    start = origin + span.start - (span.size > 0 ? 0 : kUnsizedBox / 2);
    size = span.size > 0 ? span.size : kUnsizedBox;
}

void layOut(const std::vector<ui::Control>& controls, const ViewControl* parent, size_t parentIndex,
            std::vector<ViewControl>& out)
{
    const bool inside = parent != nullptr && parent->sized;
    const i32 parentWidth = parent == nullptr ? ui::kDesignWidth : (inside ? parent->rect.width : 0);
    const i32 parentHeight = parent == nullptr ? ui::kDesignHeight : (inside ? parent->rect.height : 0);
    for (const ui::Control& control : controls) {
        ViewControl view;
        view.control = &control;
        view.parent = parentIndex;
        view.depth = parent != nullptr ? parent->depth + 1 : 0;
        view.across = ui::placeAlong(control, ui::Axis::Across, parentWidth);
        view.down = ui::placeAlong(control, ui::Axis::Down, parentHeight);
        view.sized = view.across.size > 0 && view.down.size > 0;
        spread(view.across, parent != nullptr ? parent->rect.left : 0, view.rect.left, view.rect.width);
        spread(view.down, parent != nullptr ? parent->rect.top : 0, view.rect.top, view.rect.height);
        view.ownVisible = control.visible;
        view.consoleOnly = control.number(ui::controlField::kPlatforms) == 1;
        view.shown = control.visible && !view.consoleOnly && (parent == nullptr || parent->shown);
        const size_t index = out.size();
        out.push_back(view);
        // the vector grows below: the parent is handed on as a copy
        const ViewControl self = out.back();
        layOut(control.children, &self, index, out);
    }
}

/// The reference a field holds, when it holds one.
std::optional<ui::Reference> referenceIn(const ui::Control& control, u32 field)
{
    const ui::Reference* reference = control.reference(field);
    return reference != nullptr ? std::optional<ui::Reference>(*reference) : std::nullopt;
}

/// The first of two fields that names a picture: the one with the chunk, then
/// the one by name alone.
std::optional<PictureUse> pictureIn(const ui::Control& control, u32 withChunk, u32 byName, PictureFill fill)
{
    for (const u32 field : {withChunk, byName}) {
        if (std::optional<ui::Reference> reference = referenceIn(control, field)) {
            return PictureUse{field, std::move(*reference), fill};
        }
    }
    return std::nullopt;
}

/// The style block of the text of a control: 52 of a label, 62 of a button,
/// a list, an edit and a memo.
const ui::Field* styleOf(const ui::Control& control)
{
    const u32 field = control.kind == ui::ControlKind::Label ? 52 : 62;
    const ui::Field* style = control.field(field);
    return style != nullptr && style->kind == ui::Field::Kind::List ? style : nullptr;
}

} // namespace

std::vector<ViewControl> viewControls(const ui::Layout& layout)
{
    std::vector<ViewControl> out;
    out.reserve(layout.controlCount());
    layOut(layout.roots, nullptr, ViewControl::kNoParent, out);
    return out;
}

size_t placedElsewhere(const std::vector<ViewControl>& controls)
{
    return static_cast<size_t>(std::count_if(controls.begin(), controls.end(), [](const ViewControl& view) {
        const ui::Control& c = *view.control;
        return std::abs(view.across.start - c.left) > 1 || std::abs(view.across.size - c.width) > 1 ||
               std::abs(view.down.start - c.top) > 1 || std::abs(view.down.size - c.height) > 1;
    }));
}

std::optional<size_t> controlAt(const std::vector<ViewControl>& controls, i32 x, i32 y, bool hiddenToo)
{
    for (size_t i = controls.size(); i > 0; --i) {
        const ViewControl& view = controls[i - 1];
        if ((view.shown || hiddenToo) && view.rect.contains(x, y)) {
            return i - 1;
        }
    }
    return std::nullopt;
}

std::vector<PictureUse> drawnPictures(const ui::Control& control)
{
    std::vector<PictureUse> out;
    // a panel that carries 63 is a root of a menu: OptionsPnl, of which the game drew nothing
    constexpr u32 kBareRoot = 63;
    switch (control.kind) {
    case ui::ControlKind::Panel:
    case ui::ControlKind::ListBox:
    case ui::ControlKind::Memo:
    case ui::ControlKind::Edit:
        if (control.kind == ui::ControlKind::Panel && control.field(kBareRoot) != nullptr) {
            break;
        }
        for (std::optional<PictureUse> use :
             {pictureIn(control, 51, 55, PictureFill::Inside), pictureIn(control, 54, 50, PictureFill::Frame)}) {
            if (use) {
                out.push_back(std::move(*use));
            }
        }
        break;
    case ui::ControlKind::Image:
        if (std::optional<PictureUse> use = pictureIn(control, 50, 50, PictureFill::Stretch)) {
            out.push_back(std::move(*use));
        }
        break;
    default: break;
    }
    return out;
}

std::optional<std::array<std::string, 8>> framePieceNames(const std::string& first)
{
    const size_t open = first.rfind('[');
    if (open == std::string::npos || first.size() < open + 3 || first.back() != ']') {
        return std::nullopt;
    }
    const std::string_view digits = std::string_view(first).substr(open + 1, first.size() - open - 2);
    if (!std::all_of(digits.begin(), digits.end(), [](char c) { return c >= '0' && c <= '9'; }) || digits.size() > 6) {
        return std::nullopt;
    }
    const int index = std::stoi(std::string(digits));
    std::array<std::string, 8> out;
    for (int i = 0; i < 8; ++i) {
        out[static_cast<size_t>(i)] = first.substr(0, open + 1) + std::to_string(index + i) + "]";
    }
    return out;
}

bool isFrame(const std::array<PictureSize, 8>& p)
{
    const auto w = [&p](size_t i) { return p[i].width; };
    const auto h = [&p](size_t i) { return p[i].height; };
    return h(0) == h(1) && h(1) == h(2) && h(5) == h(6) && h(6) == h(7) && w(0) == w(3) && w(3) == w(5) &&
           w(2) == w(4) && w(4) == w(7) && w(1) == w(6) && h(3) == h(4);
}

std::array<DesignRect, 8> frameRects(const DesignRect& r, const std::array<PictureSize, 8>& p)
{
    const i32 leftWidth = p[0].width;
    const i32 rightWidth = p[2].width;
    const i32 topHeight = p[0].height;
    const i32 bottomHeight = p[5].height;
    const i32 right = r.left + r.width - rightWidth;
    const i32 bottom = r.top + r.height - bottomHeight;
    const i32 across = std::max(0, r.width - leftWidth - rightWidth);
    const i32 down = std::max(0, r.height - topHeight - bottomHeight);
    return {DesignRect{r.left, r.top, leftWidth, topHeight},
            DesignRect{r.left + leftWidth, r.top, across, topHeight},
            DesignRect{right, r.top, rightWidth, topHeight},
            DesignRect{r.left, r.top + topHeight, leftWidth, down},
            DesignRect{right, r.top + topHeight, rightWidth, down},
            DesignRect{r.left, bottom, leftWidth, bottomHeight},
            DesignRect{r.left + leftWidth, bottom, across, bottomHeight},
            DesignRect{right, bottom, rightWidth, bottomHeight}};
}

DesignRect insideFrame(const DesignRect& r, const std::array<PictureSize, 8>& p)
{
    const i32 across = std::max(0, r.width - p[0].width - p[2].width);
    const i32 down = std::max(0, r.height - p[0].height - p[5].height);
    return DesignRect{r.left + p[0].width, r.top + p[0].height, across, down};
}

std::vector<TextRun> textRuns(std::string_view text)
{
    std::vector<TextRun> out;
    std::string words;
    size_t at = 0;
    while (at < text.size()) {
        const size_t mark = text.find("<I=", at);
        const size_t close = mark == std::string_view::npos ? mark : text.find('>', mark);
        const std::string_view digits =
            close == std::string_view::npos ? std::string_view() : text.substr(mark + 3, close - mark - 3);
        const bool number = !digits.empty() && digits.size() <= 4 &&
                            std::all_of(digits.begin(), digits.end(), [](char c) { return c >= '0' && c <= '9'; });
        if (!number) {
            const size_t next = mark == std::string_view::npos ? text.size() : mark + 3;
            words += text.substr(at, next - at);
            at = next;
            continue;
        }
        words += text.substr(at, mark - at);
        if (!words.empty()) {
            out.push_back(TextRun{std::move(words), -1});
            words.clear();
        }
        out.push_back(TextRun{{}, std::stoi(std::string(digits))});
        at = close + 1;
    }
    if (!words.empty()) {
        out.push_back(TextRun{std::move(words), -1});
    }
    return out;
}

TextLook textLook(const ui::Control& control)
{
    TextLook look;
    if (const ui::Reference* font = control.font()) {
        look.font = font->hasName ? font->name : font->chunk;
    }
    const ui::Field* style = styleOf(control);
    if (style == nullptr) {
        return look;
    }
    for (const ui::Field& entry : style->entries) {
        if (entry.kind != ui::Field::Kind::Number) {
            continue;
        }
        switch (entry.id) {
        case 20: look.colour = static_cast<u32>(entry.asInt) & 0xFFFFFFu; break;
        case 28: look.alignment = entry.asInt; break;
        case 31: look.height = entry.asInt; break;
        default: break;
        }
    }
    return look;
}

} // namespace th::app
