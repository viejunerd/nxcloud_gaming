// SPDX-License-Identifier: GPL-2.0-or-later
#include "skin.hpp"

#include "../core/i18n.hpp"

#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>

#include "../../vendor/json.hpp"
#include "styles/library.h"

using namespace SwitchFrontend::Ui;
using Flow::Style;
using Flow::StyleLook;
using nlohmann::json;

namespace gnx {

namespace {

constexpr const char* kClassic = "classic";
constexpr const char* kChoices = "/nx2-flow/look.json";

// ---- colours ----------------------------------------------------------------

float luma(u32 c) {
    return (0.299f * (c & 0xFF) + 0.587f * ((c >> 8) & 0xFF) +
            0.114f * ((c >> 16) & 0xFF)) / 255.0f;
}

u32 opaque(u32 c) { return c | 0xFF000000u; }

u32 readable_on(u32 fill) {
    return luma(fill) < 0.55f ? MakeColor(0xF7, 0xF8, 0xFA)
                              : MakeColor(0x1A, 0x1E, 0x24);
}

u32 from_gfx(gfx::Color c) { return MakeColor(c.r, c.g, c.b, c.a); }

gfx::Color to_gfx(u32 c) {
    return {static_cast<Uint8>(c), static_cast<Uint8>(c >> 8),
            static_cast<Uint8>(c >> 16), static_cast<Uint8>(c >> 24)};
}

// The colours every style can be given, then a style's own names for more.
const char* color_label(const std::string& name) {
    if (name == "background") return "Background";
    if (name == "background2") return "Background, lower";
    if (name == "accent") return "Accent";
    if (name == "text") return "Text";
    if (name == "textDim") return "Secondary text";
    if (name == "panel") return "Panels";
    return nullptr;
}

std::vector<std::string> color_names(const Style& style) {
    std::vector<std::string> names(std::begin(Flow::kLookColors),
                                   std::end(Flow::kLookColors));
    for (const auto& entry : style.palette)
        if (std::find(names.begin(), names.end(), entry.first) == names.end() &&
            names.size() < 16)
            names.push_back(entry.first);
    return names;
}

struct Swatch {
    const char* name;
    u32 color;
};
const Swatch kSwatches[] = {
    {"White", MakeColor(0xFF, 0xFF, 0xFF)},
    {"Snow", MakeColor(0xF3, 0xF5, 0xF8)},
    {"Silver", MakeColor(0xC9, 0xCE, 0xD6)},
    {"Grey", MakeColor(0x8A, 0x92, 0x9C)},
    {"Slate", MakeColor(0x4A, 0x52, 0x5C)},
    {"Graphite", MakeColor(0x2A, 0x2F, 0x36)},
    {"Ink", MakeColor(0x15, 0x18, 0x1D)},
    {"Black", MakeColor(0x00, 0x00, 0x00)},
    {"Navy", MakeColor(0x0E, 0x1A, 0x3A)},
    {"Blue", MakeColor(0x25, 0x63, 0xEB)},
    {"Sky", MakeColor(0x38, 0xBD, 0xF8)},
    {"Cyan", MakeColor(0x22, 0xD3, 0xEE)},
    {"Teal", MakeColor(0x14, 0xB8, 0xA6)},
    {"Xbox green", MakeColor(0x10, 0x7C, 0x10)},
    {"Green", MakeColor(0x22, 0xC5, 0x5E)},
    {"Lime", MakeColor(0xA3, 0xE6, 0x35)},
    {"Forest", MakeColor(0x1F, 0x4D, 0x2E)},
    {"Yellow", MakeColor(0xFA, 0xCC, 0x15)},
    {"Amber", MakeColor(0xF5, 0x9E, 0x0B)},
    {"Orange", MakeColor(0xF9, 0x73, 0x16)},
    {"Red", MakeColor(0xEF, 0x44, 0x44)},
    {"Crimson", MakeColor(0x9F, 0x12, 0x39)},
    {"Pink", MakeColor(0xEC, 0x48, 0x99)},
    {"Magenta", MakeColor(0xD9, 0x46, 0xEF)},
    {"Purple", MakeColor(0x8B, 0x5C, 0xF6)},
    {"Plum", MakeColor(0x3B, 0x13, 0x5C)},
    {"Brown", MakeColor(0x7C, 0x4A, 0x2D)},
    {"Sand", MakeColor(0xE9, 0xD8, 0xB4)},
    {"Cream", MakeColor(0xFF, 0xF8, 0xE7)},
};
constexpr int kSwatchCount = static_cast<int>(std::size(kSwatches));

std::string hex_of(u32 c) {
    char text[12];
    std::snprintf(text, sizeof(text), "#%02X%02X%02X", c & 0xFF,
                  (c >> 8) & 0xFF, (c >> 16) & 0xFF);
    return text;
}

// "#RRGGBB", "RRGGBB" or "#RGB"; 0 when it is not a colour.
u32 color_of_hex(std::string text) {
    text.erase(std::remove_if(text.begin(), text.end(),
                              [](char c) { return c == '#' || c == ' '; }),
               text.end());
    if (text.size() == 3)
        text = {text[0], text[0], text[1], text[1], text[2], text[2]};
    if (text.size() != 6 ||
        text.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos)
        return 0;
    unsigned long v = std::strtoul(text.c_str(), nullptr, 16);
    return MakeColor(static_cast<u8>(v >> 16), static_cast<u8>(v >> 8),
                     static_cast<u8>(v));
}

// ---- nx2-flow's buttons, for what this app does -----------------------------

// Where a style puts a button stays the style's; these are the app's actions
// in place of the ones only a NUP loader has. Safe to run twice.
void adapt(Style& style) {
    bool play = false, favorite = false;
    for (const Style::Button& b : style.buttons)
        play = play || b.action == "play" || b.action == "open";
    for (Style::Button& b : style.buttons) {
        std::string was = b.action;
        if (b.icon == "user") {
            b.action = "accounts";
        } else if (was == "play") {
            b.action = "open";
            if (b.text == "Play") b.text = "Open";
        } else if (was == "options" && !play) {
            b.action = "open";
        } else if (was == "options" || was == "start_settings") {
            b.action = favorite ? "filters" : "favorite";
            b.icon = favorite ? "more" : "star";
        } else if (was == "transfer") {
            b.action = "refresh";
            b.icon = "refresh";
        } else if (was == "views") {
            b.action = "search";
        } else if (was == "source") {
            b.action = "filters";
            b.text = "Sort";
        } else if (was == "dump" || was == "extraction") {
            b.action = "filters";
            b.icon = "more";
        } else if (was == "shelf") {
            b.action = "style";
        } else if (was == "games") {
            b.action = "tab_all";
        } else if (was == "media") {  // the movies' tab: wider, for its word
            b.action = "tab_favorites";
            b.text = "Favorites";
            b.x += 20;
            b.w += 40;
        }
        favorite = favorite || b.action == "favorite";
        if (b.text == "nx2") b.text = "NX";
    }
    for (Flow::StylePill& p : style.pills) {
        bool shout = p.label.size() > 1 && std::isupper(
            static_cast<unsigned char>(p.label[1]));
        const char* label = nullptr;
        if (p.action == "play") p.action = "open", label = "Open";
        else if (p.action == "options" || p.action == "start_settings")
            p.action = "favorite", label = "Favorite";
        else if (p.action == "shelf") p.action = "style", label = "Style";
        else if (p.action == "views") p.action = "search", label = "Search";
        else if (p.action == "transfer") p.action = "refresh", label = "Refresh";
        else if (p.action == "flip") p.action = "filters", label = "Sort";
        if (label) {
            p.label = label;
            if (shout)
                for (char& c : p.label)
                    c = static_cast<char>(
                        std::toupper(static_cast<unsigned char>(c)));
        }
    }
    for (std::string& name : style.button_row) {
        if (name == "play" || name == "options") name = "open";
        else if (name == "start_settings") name = "favorite";
        else if (name == "transfer") name = "refresh";
        else if (name == "views") name = "search";
        else if (name == "shelf") name = "style";
    }
}

const char* key_for(const std::string& action) {
    if (action == "open") return "A";
    if (action == "favorite") return "X";
    if (action == "search") return "Y";
    if (action == "filters") return "-";
    if (action == "settings") return "ZL";
    if (action == "refresh") return "ZR";
    if (action == "exit") return "+";
    if (action == "style") return "RS";
    return "";
}

const std::pair<const char*, Icon> kIcons[] = {
    {"gear", Icon::Gear}, {"power", Icon::Power}, {"link", Icon::Link},
    {"info", Icon::Info}, {"shelf", Icon::Shelf}, {"flip", Icon::Flip},
    {"check", Icon::Check}, {"search", Icon::Search},
    {"refresh", Icon::Refresh}, {"back", Icon::Back}, {"left", Icon::Left},
    {"right", Icon::Right}, {"mail", Icon::Mail}, {"play", Icon::Play},
    {"user", Icon::User}, {"warning", Icon::Warning}, {"more", Icon::More},
    {"star", Icon::Star}};

Icon icon_for(const std::string& action) {
    if (action == "settings") return Icon::Gear;
    if (action == "refresh") return Icon::Refresh;
    if (action == "exit") return Icon::Power;
    if (action == "search") return Icon::Search;
    if (action == "style") return Icon::Shelf;
    if (action == "favorite") return Icon::Star;
    if (action == "flip") return Icon::Flip;
    if (action == "accounts") return Icon::User;
    if (action == "filters") return Icon::More;
    return Icon::Info;
}

int pill_width(Font& font, const std::string& key, const std::string& label) {
    int key_w = key.empty() ? 0 : std::max(24, font.Measure(key, 16) + 14);
    return 14 + key_w + (key_w ? 8 : 0) + font.Measure(label, 17) + 16;
}

void draw_pill(Canvas& c, Font& font, int x, int y, const std::string& key,
               const std::string& label) {
    constexpr int h = 34;
    int key_w = key.empty() ? 0 : std::max(24, font.Measure(key, 16) + 14);
    c.FillRoundRect(x, y, pill_width(font, key, label), h, h / 2,
                    kColSurfaceHi);
    int pen = x + 14;
    if (key_w) {
        c.FillRoundRect(pen - 6, y + 5, key_w, h - 10, (h - 10) / 2, kColBadge);
        font.Draw(c, pen - 6 + (key_w - font.Measure(key, 16)) / 2, y + 23, key,
                  16, kColText);
        pen += key_w + 2;
    }
    font.Draw(c, pen, y + 23, label, 17, kColText);
}

constexpr int kPanelWidth = 500;
constexpr int kPanelX = kPanelW - kPanelWidth - 18;
constexpr int kPanelY = 18;
constexpr int kPanelHeight = kPanelH - 36;
constexpr int kRowPitch = 40;
constexpr int kRowsShown = 11;
constexpr int kRowsY = kPanelY + 94;

// The rows of the look's screen.
enum LookRow {
    kRowStyle = 0, kRowColor = 1,  // ... one for each colour
    kRowFont = 100, kRowSize, kRowShadow, kRowGlass, kRowBlur, kRowTint,
    kRowReflections, kRowFloating, kRowCases, kRowReset
};

}  // namespace

// ---- the styles -------------------------------------------------------------

void Skin::read_styles() {
    std::vector<Style> found = Flow::LoadStyles();
    styles_.clear();
    Style classic;
    classic.id = kClassic;
    classic.name = "Classic";
    classic.builtin = true;
    classic.description = "NXCloud Gaming's own grid: two rows of covers, the tabs "
                          "over them.";
    styles_.push_back(std::move(classic));
    for (Style& style : found) {
        adapt(style);
        styles_.push_back(std::move(style));
    }
    script_.Unload();
}

int Skin::find(const std::string& id) const {
    for (size_t i = 0; i < styles_.size(); ++i)
        if (styles_[i].id == id) return static_cast<int>(i);
    return -1;
}

void Skin::load(const std::string& home) {
    Flow::SetCardHome(home);
    Flow::MakeFolders("/nx2-flow/styles");  // where a user's go
    looks_ = Flow::LoadLooks();
    read_styles();

    std::ifstream in(Flow::OnCard(kChoices));
    json data = json::parse(in, nullptr, false);
    if (data.is_object()) {
        auto text = [](const json& value) {
            return value.is_string() ? value.get<std::string>() : std::string();
        };
        auto flag = [&data](const char* name, bool& into) {
            auto it = data.find(name);
            if (it != data.end() && it->is_boolean()) into = it->get<bool>();
        };
        flag("reflections", reflections_);
        flag("floating", floating_);
        flag("cases", cases_);
        if (data.contains("off") && data["off"].is_array())
            for (const json& id : data["off"]) off_.insert(text(id));
        int index = data.contains("style") ? find(text(data["style"])) : -1;
        if (index >= 0 && styles_[index].problem.empty()) current_ = index;
    }
    refresh_palette();
}

void Skin::save() const {
    std::ofstream out(Flow::OnCard(kChoices), std::ios::trunc);
    out << json{{"style", styles_[current_].id}, {"off", off_},
                {"reflections", reflections_}, {"floating", floating_},
                {"cases", cases_}}.dump(2);
}

void Skin::use(int index) {
    if (index == current_) return;
    current_ = index;
    script_.Unload();
    items_.clear();
    key_.clear();  // the position starts over at the selected game
    slow_ = 0;
    flipped_ = false;
    glass_ = false;
    refresh_palette();
}

void Skin::step(int direction) {
    int n = static_cast<int>(styles_.size());
    for (int i = 1; i < n; ++i) {
        int index = ((current_ + direction * i) % n + n) % n;
        if (!styles_[index].problem.empty() || off_.count(styles_[index].id))
            continue;
        use(index);
        save();
        break;
    }
    notice(trf("Style: {}", name()));
}

// A style that does not work is never left on screen: back to Classic, which
// needs no script.
void Skin::failed(const std::string& error) {
    std::string broken = style().name;
    std::fprintf(stderr, "[style] %s: %s\n", style().id.c_str(), error.c_str());
    style().problem = error;
    use(0);
    save();
    notice(trf("{} does not work: {}", broken, error));
}

const StyleLook* Skin::look_of(const std::string& id) const {
    auto it = looks_.find(id);
    return it == looks_.end() ? nullptr : &it->second;
}

void Skin::set_look(const StyleLook& look) {
    if (look.Empty()) looks_.erase(style().id);
    else looks_[style().id] = look;
    if (!Flow::SaveLooks(looks_)) notice(tr("The look could not be saved"));
    if (!classic()) {
        Flow::ApplyLook(style(), look);
        adapt(style());
        script_.Unload();
    }
    refresh_palette();
}

void Skin::plain_palette() { gfx::palette = gfx::Palette{}; }

void Skin::refresh_palette() {
    Style& st = style();
    plain_palette();
    gfx::Palette& out = gfx::palette;
    ApplyTheme(false);
    if (classic()) {
        // The same names the styles have, so that its look can be changed and
        // the panels over it match.
        const std::pair<const char*, gfx::Color*> slots[] = {
            {"background", &out.bg}, {"background2", &out.bar},
            {"accent", &out.accent}, {"text", &out.text},
            {"textDim", &out.text_dim}, {"panel", &out.surface}};
        std::map<std::string, u32> chosen;
        if (const StyleLook* look = look_of(st.id)) chosen = look->colors;
        for (const auto& [name, slot] : slots)
            if (chosen.count(name)) *slot = to_gfx(opaque(chosen[name]));
        const u32 bg = from_gfx(out.bg), text = from_gfx(out.text);
        const u32 panel = from_gfx(out.surface);
        if (chosen.count("background") && !chosen.count("background2"))
            out.bar = to_gfx(MixColor(bg, text, 0.03f));
        if (chosen.count("panel") || chosen.count("text")) {
            out.surface_hi = to_gfx(MixColor(panel, text, 0.10f));
            out.chip = to_gfx(MixColor(panel, text, 0.06f));
            out.chip_edge = to_gfx(MixColor(panel, text, 0.16f));
        }
        if (chosen.count("accent")) {
            out.focus = to_gfx(MixColor(from_gfx(out.accent),
                                        MakeColor(255, 255, 255), 0.25f));
            out.on_accent = to_gfx(readable_on(from_gfx(out.accent)));
        }
        if (chosen.count("textDim") || chosen.count("background"))
            out.faint = to_gfx(MixColor(from_gfx(out.text_dim), bg, 0.40f));
        st.palette.clear();
        for (const auto& [name, slot] : slots) st.palette[name] = from_gfx(*slot);
        g_theme_light = luma(bg) > 0.5f;
        kColBg = bg, kColSurface = panel, kColSurfaceHi = from_gfx(out.surface_hi);
        kColBadge = from_gfx(out.chip_edge), kColAccent = from_gfx(out.accent);
        kColOnAccent = from_gfx(out.on_accent), kColText = text;
        kColTextDim = from_gfx(out.text_dim), kColLine = from_gfx(out.chip_edge);
    } else {
        ApplyTheme(st.theme == "light");
        Flow::ApplyStyleColors(st);
        g_shelf_cases = cases_ && st.cases;
        g_shelf_reflections = reflections_ && st.reflection;
        g_shelf_floating = floating_ && st.floating;

        const u32 bg = opaque(kColBg);
        u32 panel = opaque(MixColor(bg, opaque(kColSurface), (kColSurface >> 24) / 255.0f));
        if (std::abs(luma(panel) - luma(bg)) < 0.015f)
            panel = MixColor(bg, opaque(kColText), 0.07f);
        u32 text = opaque(kColText), dim = opaque(kColTextDim);
        if (std::abs(luma(text) - luma(panel)) < 0.35f) text = readable_on(panel);
        if (std::abs(luma(dim) - luma(panel)) < 0.18f)
            dim = MixColor(text, panel, 0.30f);
        out.bg = to_gfx(bg);
        out.bar = to_gfx(MixColor(bg, opaque(kColHintBar), (kColHintBar >> 24) / 255.0f));
        out.surface = to_gfx(panel);
        out.surface_hi = to_gfx(MixColor(panel, text, 0.10f));
        out.accent = to_gfx(opaque(kColAccent));
        out.on_accent = to_gfx(std::abs(luma(kColOnAccent) - luma(kColAccent)) < 0.3f
                                   ? readable_on(kColAccent)
                                   : opaque(kColOnAccent));
        out.focus = to_gfx(opaque(kColFocus));
        out.text = to_gfx(text);
        out.text_dim = to_gfx(dim);
        out.error = to_gfx(opaque(kColError));
        if (g_theme_light) out.warn = {176, 104, 0};
        out.chip = to_gfx(MixColor(panel, text, 0.06f));
        out.chip_edge = to_gfx(MixColor(panel, text, 0.18f));
        out.faint = to_gfx(MixColor(dim, bg, 0.30f));
    }
    g_pixelate = classic() ? 0 : st.pixelate;
}

void Skin::drop_textures() { DropStageTextures(); }

// ---- moving -----------------------------------------------------------------

bool Skin::loops(int count) const {
    // (a short list would be seen several times over, side by side)
    return styles_[current_].endless && count >= 12 &&
           styles_[current_].navigation == "line" && !styles_[current_].arrange;
}

bool Skin::move(int dx, int dy, int count, int& selected) {
    const Style& st = styles_[current_];
    const int was = selected, lap = lap_;
    if (count <= 0) return false;
    if (st.arrange) {
        const int cols = st.arrange_columns, rows = st.arrange_rows;
        const int per_page = cols * rows, pages = (count + per_page - 1) / per_page;
        int page = selected / per_page, row = selected % per_page / cols,
            col = selected % per_page % cols;
        col += dx;
        if (col < 0) page > 0 ? (--page, col = cols - 1) : col = 0;
        if (col >= cols) page < pages - 1 ? (++page, col = 0) : col = cols - 1;
        row = std::clamp(row + dy, 0, rows - 1);
        const int to = page * per_page + row * cols + col;
        // Past the last game of the last page: to that game, when it is the
        // way that was asked for.
        if (to < count) selected = to;
        else if (page * per_page > selected || dy > 0) selected = count - 1;
        else if (dx > 0 && selected / cols != (count - 1) / cols) selected = count - 1;
    } else {
        if (dy != 0 && st.navigation == "grid") {
            const int columns = std::max(1, st.columns), to = selected + dy * columns;
            if (to >= 0 && to < count) selected = to;
            else if (dy > 0 && selected / columns < (count - 1) / columns)
                selected = count - 1;  // the last row is shorter
        } else if (dy != 0 && st.navigation == "vertical") {
            selected = std::clamp(selected + dy, 0, count - 1);
        }
        if (dx != 0) {
            int to = selected + dx;
            if (to < 0 || to >= count) {
                if (loops(count)) {
                    lap_ += to < 0 ? -1 : 1;
                    to = to < 0 ? count - 1 : 0;
                } else {
                    to = selected;
                }
            }
            selected = to;
        }
    }
    if (selected == was && lap_ == lap) return false;
    flipped_ = false;
    return true;
}

void Skin::page(int direction, int count, int& selected) {
    const Style& st = styles_[current_];
    const int n = st.arrange                  ? st.arrange_columns * st.arrange_rows
                  : st.navigation == "grid" ? std::max(1, st.columns) * 3
                                              : 6;
    if (count > 0) selected = std::clamp(selected + direction * n, 0, count - 1);
    flipped_ = false;
}

void Skin::select(const Hit& hit, int count, int& selected) {
    if (hit.game < 0 || hit.game >= count) return;
    selected = hit.game;
    if (loops(count)) lap_ = (hit.place - hit.game) / count;
    flipped_ = false;
}

bool Skin::wants_hero() const {
    if (classic()) return false;
    for (const Flow::StyleLayer& layer : styles_[current_].background)
        if (layer.type == "selected") return true;
    return false;
}

const Skin::Hit* Skin::hit(int x, int y) const {
    const float px = x / 1.5f, py = y / 1.5f;
    for (auto it = hits_.rbegin(); it != hits_.rend(); ++it)
        if (px >= it->x0 && px <= it->x1 && py >= it->y0 && py <= it->y1)
            return &*it;
    return nullptr;
}

// ---- drawing the library ------------------------------------------------------

void Skin::notice(std::string text, float seconds) {
    notice_ = std::move(text);
    notice_left_ = notice_.empty() ? 0 : seconds;
}

void Skin::draw_notice(gfx::Gfx& gfx, float dt) {
    if (notice_left_ <= 0) return;
    notice_left_ -= dt;
    const u8 alpha = static_cast<u8>(255 * std::clamp(notice_left_ / 0.3f, 0.0f, 1.0f));
    BeginStage(gfx, false);
    Font font;
    const std::string text = font.Truncate(notice_, 19, 900);
    const int w = font.Measure(text, 19) + 48, x = (kPanelW - w) / 2;
    FillRoundRectShaded(canvas_, x - 1, 71, w + 2, 44, 22, WithAlpha(kColLine, alpha),
                        WithAlpha(kColLine, alpha));
    FillRoundRectShaded(canvas_, x, 72, w, 42, 21, WithAlpha(kColSurface, alpha),
                        WithAlpha(kColSurface, alpha));
    font.Draw(canvas_, x + 24, 100, text, 19, WithAlpha(kColText, alpha));
    EndStage();
}

std::string Skin::words(const std::string& text, const SkinView& view) const {
    std::string out;
    const std::time_t now = std::time(nullptr);
    const std::tm* tm = std::localtime(&now);
    const std::pair<const char*, const char*> times[] = {
        {"time", "%H:%M"}, {"date", "%d/%m/%Y"}, {"weekday", "%a"},
        {"day", "%d"}, {"month", "%m"}, {"monthname", "%b"}, {"year", "%Y"},
        {"time12", "%I:%M"}, {"ampm", "%p"}, {"shortdate", "%d/%m"}};
    for (size_t at = 0; at < text.size();) {
        const size_t open = text.find('{', at), close = text.find('}', open);
        if (open == std::string::npos || close == std::string::npos) {
            out += text.substr(at);
            break;
        }
        out += text.substr(at, open - at);
        const std::string key = text.substr(open + 1, close - open - 1);
        at = close + 1;
        bool timed = false;
        for (const auto& [name, format] : times) {
            if (key != name || !tm) continue;
            char part[32] = "";
            std::strftime(part, sizeof(part), format, tm);
            out += key == "time12" && part[0] == '0' ? part + 1 : tr(part);
            timed = true;
        }
        if (timed) continue;
        if (key == "battery") {
            if (view.battery >= 0) out += std::to_string(view.battery) + "%";
        } else if (key == "count") {
            out += std::to_string(view.count);
        } else if (key == "index") {
            out += std::to_string(view.count ? view.selected + 1 : 0);
        } else if (key == "items") {
            out += tr(view.count == 1 ? "game" : "games");
        } else if (key == "style") {
            out += styles_[current_].name;
        } else if (key == "view") {
            out += view.tabs[view.tab];
        } else if (view.count > 0) {
            out += view.fact(view.selected, key);
        }
    }
    return out;
}

void Skin::draw(gfx::Gfx& gfx, const SkinView& view, float dt) {
    Style& st = style();
    time_ += dt;
    hits_.clear();
    const bool loop = loops(view.count);
    if (!loop) lap_ = 0;
    const int per_page = std::max(1, st.arrange_columns * st.arrange_rows);
    if (view.key != key_) {  // another list: at its game at once
        key_ = view.key;
        lap_ = 0;
        position_ = static_cast<float>(view.selected);
        page_ = static_cast<float>(view.selected / per_page);
        flipped_ = false;
    }
    const float target = static_cast<float>(view.selected + lap_ * view.count);
    position_ += (target - position_) * std::min(1.0f, dt * 11.0f);
    page_ += (view.selected / per_page - page_) * std::min(1.0f, dt * 8.0f);
    flip_ += ((flipped_ ? 1.0f : 0.0f) - flip_) * std::min(1.0f, dt * 9.0f);
    spin_ += (view.spin - spin_) * std::min(1.0f, dt * 9.0f);

    ShelfView shelf;
    shelf.x = 0, shelf.y = 58, shelf.w = kPanelW, shelf.h = kPanelH - 58 - 164;
    shelf.position = position_;
    shelf.loop = loop;
    shelf.count = view.count;
    shelf.chosen = view.selected + lap_ * view.count;
    shelf.flip = flip_;
    shelf.spin_yaw = spin_ * 3.14159265f;
    shelf.time = time_;

    for (const Style::Panel& p : st.panels) glass_ = glass_ || p.glass;
    for (const Style::Button& b : st.buttons) glass_ = glass_ || b.glass;
    BeginStage(gfx, (glass_ || st.glass_plates || st.glass_panels || st.glass_buttons) &&
                        !st.glass_off);
    glass_ = false;

    const int floor = static_cast<int>(ShelfFloorY(shelf));
    Flow::StyleSelected chosen;
    ShelfItem item;
    if (view.count > 0) {
        item = view.item(view.selected, 1, 0);
        chosen.cover = view.hero ? view.hero : item.cover;
        chosen.id = view.fact(view.selected, "file");
        chosen.name = item.title;
    }
    if (!Flow::DrawStyleBackground(canvas_, st, time_, static_cast<float>(floor), chosen)) {
        FillGradientV(canvas_, 0, 0, kPanelW, floor, kColShelfTop, kColShelfHorizon);
        FillGradientV(canvas_, 0, floor, kPanelW, kPanelH - floor, kColFloorNear, kColFloorFar);
    }
    font_.pixel = st.pixel_font;
    font_.bold = st.text_bold;
    font_.shadow = st.text_shadow;
    g_glass = st.glass;

    draw_frame(view);
    if (view.count > 0) {
        draw_games(view, shelf);
    } else {
        font_.Draw(canvas_, (kPanelW - font_.Measure(view.empty_title, 28)) / 2, 324,
                   view.empty_title, 28, kColText);
        font_.Draw(canvas_, (kPanelW - font_.Measure(view.empty_text, 19)) / 2, 368,
                   view.empty_text, 19, kColTextDim);
    }
    EndStage();
}

// Everything of the style's but its games, which are drawn over it.
void Skin::draw_frame(const SkinView& view) {
    Style& st = style();
    Canvas& c = canvas_;
    // A colour made the tint of a pane that did not say it was one: an opaque
    // one becomes as see-through as the style's glass.
    const auto tint = [](u32 color, u32 glass) {
        return (color >> 24) >= 0xC0 ? (color & 0x00FFFFFFu) | (glass & 0xFF000000u)
                                     : color;
    };
    for (Style::Panel& p : st.panels) {
        if (p.shadow)
            FillRoundRectShaded(c, p.x + 2, p.y + 4, p.w, p.h, p.radius, 0x18000000u, 0x30000000u);
        if (p.kind == "image") {
            if (const Image* img = Flow::StylePicture(st, p.file, p.img, p.loaded))
                GpuFor(c)->Picture(*img, p.x, p.y, p.x + p.w, p.y + p.h, 0, 0, 1, 1, p.alpha);
            continue;
        }
        if (!st.glass_off && (p.glass || (st.glass_panels && p.kind == "box"))) {
            FillGlass(c, p.x, p.y, p.w, p.h, p.radius, p.glass ? p.top : tint(p.top, g_glass.top),
                      p.glass ? p.bottom : tint(p.bottom, g_glass.bottom));
            glass_ = true;
        } else {
            FillRoundRectShaded(c, p.x, p.y, p.w, p.h, p.radius, p.top, p.bottom);
        }
    }
    const auto battery = [&](float x, float y, float w, float h) {
        const int pct = std::clamp(view.battery, 0, 100);
        FillRoundRectShaded(c, x, y, w, h, 3, kColTextDim, kColTextDim);
        FillRoundRectShaded(c, x + 2, y + 2, w - 4, h - 4, 2, kColBg, kColBg);
        c.FillRect(static_cast<int>(x + 3), static_cast<int>(y + 3), static_cast<int>((w - 6) * pct / 100),
                   static_cast<int>(h - 6), pct <= 15 ? kColError : kColText);
        c.FillRect(static_cast<int>(x + w), static_cast<int>(y + h * 0.3f), 3, static_cast<int>(h * 0.4f), kColTextDim);
    };
    for (const Style::Panel& p : st.panels)
        if (p.kind == "battery" && view.battery >= 0)
            battery(p.x + p.w * 0.32f, p.y + p.h * 0.16f, p.w * 0.36f, p.h * 0.30f);
    for (const Style::Text& t : st.texts) {
        if (t.blink > 0 && std::fmod(time_, t.blink) > t.blink * 0.6f) continue;
        const std::string text = words(tr(t.text), view);
        const int w = font_.Measure(text, t.size);
        const int x = t.x < 0 ? (kPanelW - w) / 2 : t.align == "center" ? t.x - w / 2 : t.align == "right" ? t.x - w : t.x;
        font_.Draw(c, x, t.y, text, t.size, t.color ? t.color : kColText);
    }
    if (st.show_battery && view.battery >= 0) {
        battery(static_cast<float>(st.battery_x), static_cast<float>(st.battery_y - 16), 34, 16);
        font_.Draw(c, st.battery_x + 44, st.battery_y, std::to_string(view.battery) + "%", st.battery_size, kColText);
    }

    // Top line: the tabs on the left, the place in the list on the right.
    int right = kPanelW - 28;
    if (st.show_counter) {
        std::string text = view.count ? trf("{} of {}", std::to_string(view.selected + 1), std::to_string(view.count)) : "";
        if (!view.counter.empty()) text += (text.empty() ? "" : "  ·  ") + view.counter;
        text = font_.Truncate(text, 17, 460);
        right -= font_.Measure(text, 17);
        font_.Draw(c, right, 38, text, 17, kColTextDim);
    }
    if (st.show_header) {
        int x = 28;
        const auto shoulder = [&](const char* key, const char* action) {
            const int w = font_.Measure(key, 14) + 14;
            c.FillRoundRect(x, 23, w, 20, 10, kColBadge);
            font_.Draw(c, x + 7, 38, key, 14, kColText);
            hits_.push_back({x - 8.0f, 8, x + w + 8.0f, 56, -1, action});
            x += w + 18;
        };
        shoulder("L", "prev_tab");
        for (size_t i = 0; i < view.tabs.size(); ++i) {
            const bool on = static_cast<int>(i) == view.tab;
            const int w = font_.Draw(c, x, 40, view.tabs[i], 19, on ? kColText : kColTextDim);
            if (on) c.FillRoundRect(x, 48, w, 3, 1, kColAccent);
            hits_.push_back({x - 9.0f, 8, x + w + 9.0f, 56, -1, "tab_" + std::to_string(i)});
            x += w + 20;
        }
        shoulder("R", "next_tab");
    }
    if (st.show_clock) {
        const std::string clock = words("{time}", view);
        const int w = font_.Measure(clock, st.clock_size);
        font_.Draw(c, st.clock_x < 0 ? (kPanelW - w) / 2 : st.clock_x, st.clock_y, clock, st.clock_size,
                   st.clock_color ? st.clock_color : kColText);
    }

    // The chosen game's name, and a line about it.
    if (view.count > 0) {
        const int room = kPanelW - 2 * 220;
        const auto place = [](const std::string& align, int x, int w) {
            const int at = x >= 0 ? x : kPanelW / 2;
            return align == "left" ? at : align == "right" ? at - w : at - w / 2;
        };
        // A line written in a box of the style's has the box's width, not the screen's.
        const auto room_at = [&](const std::string& align, int x, int y) {
            const float at = static_cast<float>(x >= 0 ? x : kPanelW / 2), base = static_cast<float>(y);
            float most = room;
            for (const Style::Panel& p : st.panels) {
                if (p.kind != "box" || p.w >= kPanelW || at < p.x || at > p.x + p.w || base < p.y || base > p.y + p.h)
                    continue;
                const float left = at - p.x, right = p.x + p.w - at;
                most = std::min(most, (align == "left" ? right : align == "right" ? left : 2 * std::min(left, right)) - 28);
            }
            return static_cast<int>(std::max(most, 60.0f));
        };
        if (st.show_title) {
            const int title_at = st.title_y < 0 ? kPanelH + st.title_y : st.title_y;
            const std::string title = view.fact(view.selected, "title");
            std::vector<std::string> lines = {font_.Truncate(title, st.title_size, room_at(st.title_align, st.title_x, title_at))};
            if (st.title_width > 0 && st.title_lines > 1) {
                lines = WrapLines(font_, title, st.title_size, st.title_width);
                if (static_cast<int>(lines.size()) > st.title_lines) {
                    lines.resize(static_cast<size_t>(st.title_lines));
                    lines.back() = font_.Truncate(lines.back() + " …", st.title_size, st.title_width);
                }
            }
            int y = title_at;
            for (const std::string& line : lines) {
                font_.Draw(c, place(st.title_align, st.title_x, font_.Measure(line, st.title_size)), y, line, st.title_size,
                           st.title_color ? st.title_color : kColText);
                y += st.title_size * 6 / 5;
            }
        }
        if (st.show_subtitle) {
            const int line_at = st.subtitle_y < 0 ? kPanelH + st.subtitle_y : st.subtitle_y;
            const std::string line = font_.Truncate(
                view.fact(view.selected, st.pixel_font ? "publisher" : "line"),  // (wide letters, in a box made for a name)
                st.subtitle_size, room_at(st.subtitle_align, st.subtitle_x, line_at));
            font_.Draw(c, place(st.subtitle_align, st.subtitle_x, font_.Measure(line, st.subtitle_size)),
                       line_at, line, st.subtitle_size,
                       st.subtitle_color ? st.subtitle_color : kColTextDim);
        }
    }

    // Buttons. Their words are on a fill of their own: the shadow made for
    // text over the backdrop would smear them.
    font_.shadow = 0;
    constexpr int kBarY = kPanelH - 22 - 30;
    if (st.show_pills) {
        std::vector<Flow::StylePill> pills = st.pills;
        if (pills.empty())
            pills = {{"open", "Open"}, {"favorite", "Favorite"}, {"search", "Search"}, {"filters", "Sort"}, {"style", "Style"}};
        for (Flow::StylePill& p : pills) p.label = tr(p.label);
        int total = -10;
        for (const Flow::StylePill& p : pills) total += pill_width(font_, key_for(p.action), p.label) + 10;
        int x = (kPanelW - total) / 2;
        for (const Flow::StylePill& p : pills) {
            const int w = pill_width(font_, key_for(p.action), p.label);
            draw_pill(c, font_, x, kBarY - 17, key_for(p.action), p.label);
            hits_.push_back({static_cast<float>(x), kBarY - 22.0f, static_cast<float>(x + w), kBarY + 22.0f, -1, p.action});
            x += w + 10;
        }
    }
    const auto round_button = [&](const std::string& action, int x, int y, int r) {
        FillDisc(c, static_cast<float>(x), static_cast<float>(y), r + 1.5f, kColLine);
        FillDisc(c, static_cast<float>(x), static_cast<float>(y), static_cast<float>(r), kColSurfaceHi);
        DrawIcon(c, icon_for(action), static_cast<float>(x), static_cast<float>(y), r * 1.05f, kColText);
        const std::string key = key_for(action);
        if (!key.empty()) {
            const int w = std::max(22, font_.Measure(key, 14) + 12);
            c.FillRoundRect(x + r - w / 2 - 2, y - r - 6, w, 20, 10, kColBadge);
            font_.Draw(c, x + r - font_.Measure(key, 14) / 2 - 2, y - r + 9, key, 14, kColText);
        }
        hits_.push_back({static_cast<float>(x - r), static_cast<float>(y - r), static_cast<float>(x + r), static_cast<float>(y + r), -1, action});
    };
    int row_x = kPanelW / 2 - (static_cast<int>(st.button_row.size()) - 1) * st.button_row_gap / 2;
    for (const std::string& action : st.button_row) {
        round_button(action, row_x, st.button_row_y, 34);
        row_x += st.button_row_gap;
    }
    for (Style::Button& b : st.buttons) {
        const float bw = b.w > 0 ? b.w : b.size, bh = b.h > 0 ? b.h : b.size;
        const float half = std::min(bw, bh) / 2, hw = bw / 2, hh = bh / 2;
        const float r = b.shape == "circle" ? half : b.shape == "rounded" ? half * 0.48f : 2.0f;
        hits_.push_back({b.x - hw, b.y - hh, b.x + hw, b.y + hh, -1, b.action});
        if (b.shadow) FillRoundRectShaded(c, b.x - hw + 1, b.y - hh + 3, bw, bh, r, 0x22000000u, 0x22000000u);
        if (b.ring != 0 && b.ring_width > 0)
            FillRoundRectShaded(c, b.x - hw - b.ring_width, b.y - hh - b.ring_width, bw + 2 * b.ring_width,
                                bh + 2 * b.ring_width, r + b.ring_width, b.ring, b.ring);
        const bool on = (b.action == "tab_all" && view.tab == 0) ||
                        (b.action == "tab_favorites" && view.tabs[view.tab] == tr("Favorites"));
        const u32 back = on && b.active_background ? b.active_background : b.background;
        const u32 color = on && b.active_color ? b.active_color : b.color;
        if (!st.glass_off && (b.glass || st.glass_buttons)) {
            FillGlass(c, b.x - hw, b.y - hh, bw, bh, r, b.glass ? back : tint(back, g_glass.top),
                      b.glass ? back : tint(back, g_glass.bottom));
            glass_ = true;
        } else {
            FillRoundRectShaded(c, b.x - hw, b.y - hh, bw, bh, r, back, back);
        }
        if (const Image* img = Flow::StylePicture(st, b.file, b.img, b.loaded)) {
            const float in = half - b.size * 0.14f;
            GpuFor(c)->Picture(*img, b.x - in, b.y - in, b.x + in, b.y + in, 0, 0, 1, 1, 1);
        } else {
            const bool text = !b.text.empty();
            for (const auto& [name, icon] : kIcons)
                if (b.icon == name)
                    DrawIcon(c, icon, b.x, text ? b.y - b.size * 0.12f : b.y, b.size * (text ? 0.40f : 0.56f), color);
        }
        if (!b.text.empty()) {
            const std::string text = words(tr(b.text), view);
            int size = static_cast<int>(b.text_size);
            while (size > 11 && font_.Measure(text, size) > bw - 8) --size;  // a longer word than the style's
            const bool under = (!b.icon.empty() || !b.file.empty()) && bw <= bh * 1.5f;
            font_.Draw(c, static_cast<int>(b.x) - font_.Measure(text, size) / 2,
                       static_cast<int>(under ? b.y + bh * 0.32f : b.y + size * 0.36f), text, size, color);
        }
        const std::string key = b.hint && st.labels ? key_for(b.action) : "";
        if (!key.empty()) {
            const int w = std::max(22, font_.Measure(key, 14) + 12);
            const int x = static_cast<int>(b.x + hw - w + 6), y = static_cast<int>(b.y - hh - 8);
            c.FillRoundRect(x, y, w, 20, 10, kColBadge);
            font_.Draw(c, x + (w - font_.Measure(key, 14)) / 2, y + 15, key, 14, kColText);
        }
    }
    if (st.start_hint && view.count > 0) {
        const int w = pill_width(font_, "A", tr("Open"));
        draw_pill(c, font_, kPanelW - 40 - w, kBarY - 17, "A", tr("Open"));
        hits_.push_back({kPanelW - 40.0f - w, kBarY - 22.0f, kPanelW - 40.0f, kBarY + 22.0f, -1, "open"});
    }
    if (st.show_corners) {
        round_button("settings", 56, kBarY, 30);
        round_button("refresh", 138, kBarY, 30);
        round_button("exit", kPanelW - 56, kBarY, 30);
    }
    font_.shadow = st.text_shadow;
}

// Asks the style's layout.js where each game stands, and draws them there.
bool Skin::draw_games(const SkinView& view, const ShelfView& shelf) {
    Style& st = style();
    std::string error;
    if (script_.Loaded() != st.id && !script_.Load(st, error)) {
        failed(error);
        return false;
    }
    Flow::LayoutInput in;
    in.count = shelf.count;
    in.position = shelf.position;
    in.selected = shelf.chosen;
    in.time = shelf.time;
    in.flip = shelf.flip;
    in.x = shelf.x, in.y = shelf.y, in.w = shelf.w, in.h = shelf.h;
    in.case_h = ShelfCaseHeight(shelf);
    in.floor = ShelfFloorY(shelf);
    in.loop = shelf.loop;
    in.gpu = true;
    in.columns = st.columns;
    in.palette = &st.palette;
    std::vector<int> slots;
    if (st.arrange) {  // pages of places: the games in order, then empty ones
        const int per_page = st.arrange_columns * st.arrange_rows;
        slots.assign(static_cast<size_t>((shelf.count + per_page - 1) / per_page * per_page), -1);
        for (int i = 0; i < shelf.count; ++i) slots[i] = i;
        in.slots = &slots;
        in.selected_slot = view.selected;
        in.page = page_;
        in.page_columns = st.arrange_columns;
        in.page_rows = st.arrange_rows;
    }
    std::vector<Flow::LayoutItem> before;
    before.swap(items_);
    if (!script_.Layout(in, items_, error)) {
        // A frame's budget missed now and then is the console being busy:
        // the last layout stands in for it.
        if (error.find("interrupted") != std::string::npos && ++slow_ < 4 && !before.empty()) {
            items_.swap(before);
        } else {
            failed(error);
            return false;
        }
    } else {
        slow_ = 0;
    }

    const bool own_panel = st.layout_source.find("$panel") != std::string::npos ||
                           st.layout_source.find("colors.panel") != std::string::npos;
    std::vector<ShelfPlaced> placed;
    struct Seen {
        float cover = 0, icon = 0;
    };
    std::map<int, Seen> seen;
    const auto shown = [&](int place) { return shelf.loop || (place >= 0 && place < shelf.count); };
    for (const Flow::LayoutItem& it : items_) {
        if (!it.empty && !shown(it.place)) continue;
        ShelfPlaced p;
        p.place = it.place;
        p.pose.cx = it.x, p.pose.cy = it.y, p.pose.h = it.h;
        p.pose.yaw = it.yaw, p.pose.pitch = it.pitch, p.pose.roll = it.roll;
        p.pose.shade = std::clamp(it.shade, 0.0f, 1.0f);
        p.pose.aspect = std::clamp(it.aspect, 0.05f, 40.0f);
        p.pose.depth = std::clamp(it.depth, 0.0f, 1.0f);
        p.pose.plain = it.plain || !g_shelf_cases;
        p.pose.crop = it.crop;
        p.pose.radius = std::clamp(it.radius, 0.0f, 0.5f);
        p.reflect = it.reflect;
        p.z = it.z;
        p.icon = it.icon;
        p.gloss = it.gloss;
        p.outline = it.outline;
        p.outline_color = st.outline_color;
        p.plate_pad = it.plate_pad, p.plate_pad_y = it.plate_pad_y, p.plate_radius = it.plate_radius;
        p.plate_top = it.plate_top, p.plate_bottom = it.plate_bottom;
        if (st.plate_color && it.h >= 30 && it.plate_pad >= 3 && !own_panel) {
            p.plate_top = (p.plate_top & 0xFF000000u) | (st.plate_color & 0x00FFFFFFu);
            p.plate_bottom = (p.plate_bottom & 0xFF000000u) |
                             (MixColor(st.plate_color, MakeColor(0, 0, 0), 0.06f) & 0x00FFFFFFu);
        }
        const bool plate = it.plate_pad > 0 || it.plate_pad_y > 0;
        p.plate_glass = !st.glass_off && (it.plate_glass || (st.glass_plates && plate && it.h >= 30));
        if (p.plate_glass && !it.plate_glass) {
            const auto tint = [](u32 color, u32 glass) {
                return (color >> 24) >= 0xC0 ? (color & 0x00FFFFFFu) | (glass & 0xFF000000u) : color;
            };
            p.plate_top = tint(p.plate_top, st.glass.top);
            p.plate_bottom = tint(p.plate_bottom, st.glass.bottom);
        }
        glass_ = glass_ || p.plate_glass;
        p.empty = it.empty;
        const auto model = st.models.find(it.model);
        if (!it.model.empty() && model != st.models.end() && !model->second.tris.empty()) p.model = &model->second;
        if (!it.empty) {
            Seen& s = seen[ShelfIndex(shelf, it.place)];
            float& height = it.icon ? s.icon : s.cover;
            height = std::max(height, it.h * 1.5f);
        }
        placed.push_back(p);
    }

    // Where each game was drawn, for taps: lowest first, so that the one on
    // top is found first from the end.
    std::vector<const Flow::LayoutItem*> by_z;
    for (const Flow::LayoutItem& it : items_) by_z.push_back(&it);
    std::stable_sort(by_z.begin(), by_z.end(),
                     [](const Flow::LayoutItem* a, const Flow::LayoutItem* b) { return a->z < b->z; });
    std::vector<Hit> games;
    for (const Flow::LayoutItem* it : by_z) {
        // An empty item of a game is its panel (its row, its card).
        if (it->slot >= 0 && it->empty) continue;
        if (it->place < 0 && !shelf.loop) continue;
        if (!shown(it->place)) continue;
        const float front = it->h * std::clamp(it->aspect, 0.05f, 40.0f), side = it->h * std::max(0.0f, it->depth);
        const float w = it->yaw == 0 ? front : front * std::fabs(std::cos(it->yaw)) + side * std::fabs(std::sin(it->yaw));
        games.push_back({it->x - w / 2 - it->plate_pad, it->y - it->h / 2 - it->plate_pad_y, it->x + w / 2 + it->plate_pad,
                         it->y + it->h / 2 + it->plate_pad_y, ShelfIndex(shelf, it->place), {}, it->place});
    }
    hits_.insert(hits_.begin(), games.begin(), games.end());  // buttons stay over them

    DrawShelfPlaced(canvas_, font_, shelf, std::move(placed),
                    [&](int index) { return view.item(index, seen[index].cover, seen[index].icon); });

    // The names and facts a style writes beside its games.
    for (const Flow::LayoutItem& it : items_) {
        if (!it.label || !shown(it.place)) continue;
        const int index = ShelfIndex(shelf, it.place);
        const u8 alpha = static_cast<u8>(std::clamp(it.label_alpha, 0.0f, 1.0f) * 255);
        const auto put = [&](const std::string& text, int size, u32 plain, float dy) {
            const u32 color = plain == kColText && it.label_accent     ? kColAccent
                              : plain == kColText && it.label_color    ? it.label_color
                              : plain == kColTextDim && it.label_dim ? it.label_dim
                                                                       : plain;
            const std::string line = font_.Truncate(text, size, static_cast<int>(it.label_width));
            const int w = font_.Measure(line, size);
            const float x = it.x + it.label_dx - (it.label_align == "center" ? w / 2.0f : it.label_align == "right" ? w : 0);
            font_.Draw(canvas_, static_cast<int>(x), static_cast<int>(it.y + it.label_dy + dy), line, size, WithAlpha(color, alpha));
        };
        float dy = 0;
        const float grow = st.text_scale;
        const int size = static_cast<int>(std::lround(it.label_size * grow)), small = static_cast<int>(std::lround(it.line_size * grow));
        if (it.label_title) {
            put(view.fact(index, "title"), size, kColText, 0);
            dy = it.label_gap >= 0 ? size + it.label_gap * grow : size * 1.25f;
        }
        const std::string publisher = it.label_sub ? view.fact(index, "publisher") : "";
        if (!publisher.empty()) {
            put(publisher, std::max(10, size * 3 / 4), kColTextDim, dy);
            dy += size;
        }
        for (const std::string& field : it.fields) {
            const std::string text = view.fact(index, field);
            if (text.empty()) continue;
            put(text, small, kColTextDim, dy + (dy > 0 && it.label_gap < 0 ? 4 : 0));
            dy += small * 1.45f;
        }
    }
    return true;
}

// ---- the panels -----------------------------------------------------------------

void Skin::draw_panel(gfx::Gfx& gfx, const std::string& title, const std::string& subtitle,
                      const std::vector<Row>& rows, int cursor, int& first,
                      const std::vector<std::pair<std::string, std::string>>& hints) {
    BeginStage(gfx, false);
    Canvas& c = canvas_;
    Font font;
    const int x = kPanelX, y = kPanelY, w = kPanelWidth, h = kPanelHeight;
    const u32 bg = from_gfx(gfx::palette.bg), text = from_gfx(gfx::palette.text), dim = from_gfx(gfx::palette.text_dim);
    const u32 accent = from_gfx(gfx::palette.accent), on_accent = from_gfx(gfx::palette.on_accent);
    const u32 line = from_gfx(gfx::palette.chip_edge);
    FillRoundRectShaded(c, x + 2, y + 6, w, h, 18, 0x30000000u, 0x30000000u);
    FillRoundRectShaded(c, x - 1, y - 1, w + 2, h + 2, 19, line, line);
    FillRoundRectShaded(c, x, y, w, h, 18, WithAlpha(bg, 0xF6), WithAlpha(bg, 0xF6));
    font.Draw(c, x + 26, y + 44, tr(title), 24, text);
    font.Draw(c, x + 26, y + 68, font.Truncate(subtitle, 16, w - 52), 16, dim);
    c.FillRect(x + 26, y + 82, w - 52, 1, line);

    const int count = static_cast<int>(rows.size());
    first = std::clamp(first, cursor - kRowsShown + 1, cursor);
    first = std::clamp(first, 0, std::max(0, count - kRowsShown));
    panel_first_ = first;
    panel_rows_ = count;
    const std::vector<std::string> names = color_names(style());
    for (int i = first; i < std::min(count, first + kRowsShown); ++i) {
        const Row& row = rows[i];
        const int ry = kRowsY + (i - first) * kRowPitch;
        const bool on = i == cursor;
        if (on) c.FillRoundRect(x + 14, ry, w - 28, kRowPitch - 4, 10, accent);
        const u32 fg = on ? on_accent : text;
        int right = x + w - 30;
        if (row.id >= kRowColor && row.id < kRowFont) {  // its colour
            const u32 color = Flow::StyleColor(style(), names[row.id - kRowColor]);
            right -= 30;
            c.FillRoundRect(right - 1, ry + 5, 28, 26, 7, on ? on_accent : line);
            c.FillRoundRect(right + 1, ry + 7, 24, 22, 6, opaque(color));
            right -= 10;
        }
        const std::string value = font.Truncate(row.arrows ? "‹ " + row.value + " ›" : row.value, 16, 220);
        const int vw = font.Measure(value, 16);
        font.Draw(c, right - vw, ry + 24, value, 16, on ? on_accent : dim);
        font.Draw(c, x + 28, ry + 25, font.Truncate(row.label, 17, right - vw - 16 - (x + 28)), 17, fg);
    }
    if (count > kRowsShown) {  // where in the list this is
        const float track = kRowsShown * kRowPitch - 4.0f, bar = track * kRowsShown / count;
        const float at = kRowsY + (track - bar) * first / (count - kRowsShown);
        FillRoundRectShaded(c, x + w - 8, kRowsY, 3, track, 1.5f, line, line);
        FillRoundRectShaded(c, x + w - 8, at, 3, bar, 1.5f, dim, dim);
    }
    int hy = kRowsY + kRowsShown * kRowPitch + 22;
    for (const std::string& said : WrapLines(font, tr(rows[cursor].help), 15, w - 52)) {
        if (hy > y + h - 46) break;
        font.Draw(c, x + 26, hy, said, 15, dim);
        hy += 20;
    }
    int hx = x + 26;
    for (const auto& [key, english] : hints) {
        const std::string label = tr(english);
        const int kw = std::max(22, font.Measure(key, 14) + 12);
        c.FillRoundRect(hx, y + h - 32, kw, 20, 10, line);
        font.Draw(c, hx + (kw - font.Measure(key, 14)) / 2, y + h - 17, key, 14, text);
        hx += kw + 6;
        hx += font.Draw(c, hx, y + h - 17, label, 14, dim) + 16;
    }
    EndStage();
}

bool Skin::tap_panel(int px, int py) {
    const int x = static_cast<int>(px / 1.5f), y = static_cast<int>(py / 1.5f);
    if (x < kPanelX || x > kPanelX + kPanelWidth || !panel_cursor_) return false;
    const int row = y >= kRowsY ? (y - kRowsY) / kRowPitch : -1;
    if (row >= 0 && row < kRowsShown && panel_first_ + row < panel_rows_) *panel_cursor_ = panel_first_ + row;
    return true;
}

bool Skin::panel_row(int px, int py, SDL_Rect* rect) const {
    const int x = static_cast<int>(px / 1.5f), y = static_cast<int>(py / 1.5f);
    const int row = y >= kRowsY ? (y - kRowsY) / kRowPitch : -1;
    if (x < kPanelX || x > kPanelX + kPanelWidth || row < 0 || row >= kRowsShown || panel_first_ + row >= panel_rows_)
        return false;
    *rect = {(kPanelX + 14) * 3 / 2, (kRowsY + row * kRowPitch) * 3 / 2, (kPanelWidth - 28) * 3 / 2, (kRowPitch - 4) * 3 / 2};
    return true;
}

void Skin::open_styles() {
    styles_was_ = styles_cursor_ = current_;
    styles_first_ = std::max(0, current_ - 3);
    panel_cursor_ = &styles_cursor_;
}

// The library behind the list shows the style under the cursor: A keeps it,
// B goes back to the one there was.
bool Skin::update_styles(const SkinInput& input) {
    const int count = static_cast<int>(styles_.size());
    if (input.b) {
        use(styles_was_);
        save();
        return false;
    }
    styles_cursor_ = (styles_cursor_ + (input.down ? 1 : 0) - (input.up ? 1 : 0) + count) % count;
    Style& st = styles_[styles_cursor_];
    if (current_ != styles_cursor_ && st.problem.empty()) use(styles_cursor_);
    if (input.left || input.right) {
        if (!off_.erase(st.id)) off_.insert(st.id);
        save();
    }
    if (input.a) {
        if (!st.problem.empty()) {
            notice(tr("This style cannot be used"));
            return true;
        }
        off_.erase(st.id);
        save();
        return false;
    }
    if (input.x || input.y) {
        const std::string keep = styles_[styles_was_].id;
        if (input.x) {
            std::string to, error;
            if (classic()) error = "Classic has no files to copy";
            if (error.empty() && Flow::CopyStyle(st, to, error))
                notice(trf("Copied to styles/{}", to.substr(to.rfind('/') + 1)));
            else
                notice(tr(error));
        } else {
            notice(tr("Styles read again"));
        }
        const std::string at = st.id;
        read_styles();
        current_ = styles_was_ = std::max(0, find(keep));
        styles_cursor_ = std::max(0, find(at));
        if (styles_[styles_cursor_].problem.empty()) current_ = styles_cursor_;
        key_.clear();
        refresh_palette();
    }
    return true;
}

void Skin::draw_styles(gfx::Gfx& gfx) {
    std::vector<Row> rows;
    for (const Style& st : styles_) {
        Row row;
        row.id = -1;
        row.label = (st.name.empty() ? st.id : st.name) + (st.builtin ? "" : std::string("  ") + tr("(yours)"));
        row.value = tr(!st.problem.empty() ? "Error" : off_.count(st.id) ? "Not in the cycle" : "In the cycle");
        row.arrows = st.problem.empty();
        row.help = st.problem.empty() ? tr(st.description) : trf("Cannot be used: {}", st.problem);
        if (!st.builtin && !st.author.empty()) row.help += "  " + trf("By {}.", st.author);
        rows.push_back(std::move(row));
    }
    panel_cursor_ = &styles_cursor_;
    draw_panel(gfx, "Styles", tr("Press the right stick in the library to go through the ones in the cycle"), rows, styles_cursor_, styles_first_,
               {{"A", "Use"}, {"‹ ›", "In the cycle"}, {"X", "Copy to SD"}, {"Y", "Reload"}, {"B", "Back"}});
}

void Skin::open_look() {
    look_cursor_ = look_first_ = 0;
    panel_cursor_ = &look_cursor_;
}

std::vector<Skin::Row> Skin::look_rows() const {
    const Style& st = styles_[current_];
    const StyleLook* found = look_of(st.id);
    const StyleLook look = found ? *found : StyleLook{};
    const std::string own = tr("The style's");
    std::vector<Row> rows;
    rows.push_back({kRowStyle, tr("Style"), st.name, "Another style, shown at once. Each keeps a look of its own. A: the whole list.", true});
    const std::vector<std::string> names = color_names(st);
    for (size_t i = 0; i < names.size(); ++i) {
        const char* label = color_label(names[i]);
        std::string value = own;
        auto chosen = look.colors.find(names[i]);
        if (chosen != look.colors.end()) {
            value = hex_of(chosen->second);
            for (const Swatch& swatch : kSwatches)
                if ((swatch.color & 0x00FFFFFFu) == (chosen->second & 0x00FFFFFFu)) value = tr(swatch.name);
        }
        rows.push_back({kRowColor + static_cast<int>(i), label ? std::string(tr(label)) : trf("Colour: {}", names[i]), value,
                        label ? "A: any colour, as #RRGGBB. X: the style's own again. Text that would be hard to read on it changes too."
                              : "A colour this style has a name for. A: any colour, as #RRGGBB. X: the style's own again.",
                        true});
    }
    if (!classic()) {
        const auto pick = [&own](const std::string& value, std::initializer_list<std::pair<const char*, const char*>> options) {
            for (const auto& [key, label] : options)
                if (value == key) return std::string(tr(label));
            return own;
        };
        const float size = look.text_size, blur = look.glass_blur;
        rows.push_back({kRowFont, tr("Font"), pick(look.font, {{"menu", "Normal"}, {"bold", "Bold"}, {"pixel", "Pixels"}}),
                        "The font of the library's text.", true});
        rows.push_back({kRowSize, tr("Text size"),
                        size <= 0 ? own : tr(size < 0.95f ? "Smaller" : size < 1.15f ? "Larger" : size < 1.3f ? "Large" : "Largest"),
                        "The size of the library's text.", true});
        rows.push_back({kRowShadow, tr("Text shadow"), tr(look.shadow == "on" ? "On" : look.shadow == "off" ? "Off" : "Automatic"),
                        "Automatic: only when your colours make the text hard to read.", true});
        rows.push_back({kRowGlass, tr("Glass"), pick(look.glass, {{"on", "On"}, {"off", "Off"}}),
                        "What is behind the panels, blurred and tinted. On makes all of them glass; off, none.", true});
        rows.push_back({kRowBlur, tr("Glass blur"), blur < 0 ? own : trc("blur", blur < 12 ? "Light" : blur < 26 ? "Medium" : "Strong"),
                        "How much what is behind the glass is blurred.", true});
        std::string tint = own;
        if (look.glass_tint)
            tint = (look.glass_tint & 0x00FFFFFFu) == 0x00FFFFFFu ? ((look.glass_tint >> 24) > 0x50 ? "Frosted" : "Clear")
                   : luma(look.glass_tint) < 0.1f                 ? "Smoke"
                                                                  : "Accent";
        rows.push_back({kRowTint, tr("Glass tint"), tr(tint), "The colour the glass is tinted with.", true});
        const auto on = [](bool value) { return tr(value ? "On" : "Off"); };
        rows.push_back({kRowReflections, tr("Reflections"), on(reflections_), "The games reflected in the floor, in every style that has one.", true});
        rows.push_back({kRowFloating, tr("Floating"), on(floating_), "The games that are not chosen hover a little, in every style that does it.", true});
        rows.push_back({kRowCases, tr("3D cases"), on(cases_), "Covers as boxes with a spine. Off: flat cards, in every style.", true});
    }
    rows.push_back({kRowReset, tr("The style's own look again"), "", "Undoes every change of yours to this style.", false});
    return rows;
}

bool Skin::update_look(const SkinInput& input, const std::function<std::string(const std::string&)>& ask) {
    if (input.b) return false;
    const std::vector<Row> rows = look_rows();
    const int count = static_cast<int>(rows.size());
    look_cursor_ = (std::min(look_cursor_, count - 1) + (input.down ? 1 : 0) - (input.up ? 1 : 0) + count) % count;
    const int id = rows[look_cursor_].id;
    const int dir = (input.right ? 1 : 0) - (input.left ? 1 : 0);
    const StyleLook* found = look_of(style().id);
    StyleLook look = found ? *found : StyleLook{};

    if (id == kRowStyle) {
        if (dir) step(dir);
        return true;  // A is the caller's: it opens the list
    }
    if (id >= kRowColor && id < kRowFont) {
        const std::string name = color_names(style())[id - kRowColor];
        if (input.x) {
            look.colors.erase(name);
        } else if (input.a) {
            const std::string typed = ask(hex_of(Flow::StyleColor(style(), name)));
            const u32 color = color_of_hex(typed);
            if (!color) {
                if (!typed.empty()) notice(tr("Not a colour: write it as #RRGGBB"));
                return true;
            }
            look.colors[name] = color;
        } else if (dir) {  // the style's own, then each swatch, round
            int at = -1;
            auto chosen = look.colors.find(name);
            if (chosen != look.colors.end()) {
                at = 0;
                for (int i = 0; i < kSwatchCount; ++i)
                    if ((kSwatches[i].color & 0x00FFFFFFu) == (chosen->second & 0x00FFFFFFu)) at = i;
            }
            at = (at + 1 + dir + kSwatchCount + 1) % (kSwatchCount + 1) - 1;
            if (at < 0) look.colors.erase(name);
            else look.colors[name] = kSwatches[at].color;
        } else {
            return true;
        }
        set_look(look);
        return true;
    }
    if (id == kRowReset) {
        if (input.a) {
            set_look(StyleLook{});
            notice(trf("{}: its own look again", name()));
        }
        return true;
    }

    const int turn = dir ? dir : input.a ? 1 : 0;
    if (id == kRowReflections || id == kRowFloating || id == kRowCases) {
        if (!turn) return true;
        bool& value = id == kRowReflections ? reflections_ : id == kRowFloating ? floating_ : cases_;
        value = !value;
        save();
        refresh_palette();
        return true;
    }
    if (!turn && !input.x) return true;
    // The next of a list of choices, the first being "the style's".
    const auto next = [&](auto& value, auto same, const auto& options) {
        const int n = static_cast<int>(std::size(options));
        int at = 0;
        for (int i = 0; i < n; ++i)
            if (same(options[i], value)) at = i;
        value = options[input.x ? 0 : (at + turn + n) % n];
    };
    const auto equal = [](const auto& a, const auto& b) { return a == b; };
    const auto near = [](float a, float b) { return std::abs(a - b) < 0.01f; };
    const std::vector<std::string> kFonts = {"", "menu", "bold", "pixel"}, kOnOff = {"", "on", "off"};
    const std::vector<float> kSizes = {0, 0.9f, 1.12f, 1.25f, 1.4f}, kBlurs = {-1, 8, 18, 32};
    const std::vector<u32> kTints = {0u, MakeColor(0xFF, 0xFF, 0xFF, 0x38), MakeColor(0xFF, 0xFF, 0xFF, 0x78),
                                     MakeColor(0x10, 0x14, 0x1A, 0x70), WithAlpha(Flow::StyleColor(style(), "accent"), 0x48)};
    switch (id) {
        case kRowFont: next(look.font, equal, kFonts); break;
        case kRowSize: next(look.text_size, near, kSizes); break;
        case kRowShadow: next(look.shadow, equal, kOnOff); break;
        case kRowGlass: next(look.glass, equal, kOnOff); break;
        case kRowBlur: next(look.glass_blur, near, kBlurs); break;
        case kRowTint: next(look.glass_tint, equal, kTints); break;
        default: return true;
    }
    set_look(look);
    return true;
}

void Skin::draw_look(gfx::Gfx& gfx) {
    const std::vector<Row> rows = look_rows();
    look_cursor_ = std::min(look_cursor_, static_cast<int>(rows.size()) - 1);
    panel_cursor_ = &look_cursor_;
    const int id = rows[look_cursor_].id;
    std::vector<std::pair<std::string, std::string>> hints;
    if (id == kRowStyle) hints = {{"‹ ›", "Style"}, {"A", "All styles"}, {"B", "Back"}};
    else if (id < kRowFont) hints = {{"‹ ›", "Colour"}, {"A", "#RRGGBB"}, {"X", "The style's"}, {"B", "Back"}};
    else if (id == kRowReset) hints = {{"A", "Undo all"}, {"B", "Back"}};
    else if (id >= kRowReflections) hints = {{"‹ ›", "Change"}, {"B", "Back"}};
    else hints = {{"‹ ›", "Change"}, {"X", "The style's"}, {"B", "Back"}};
    draw_panel(gfx, "Style and colours", name() + (look_of(style().id) ? std::string("  ") + tr("(changed)") : ""), rows, look_cursor_, look_first_, hints);
}

}  // namespace gnx
