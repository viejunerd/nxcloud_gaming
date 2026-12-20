#pragma once

#include <SDL2/SDL.h>
#include <SDL2/SDL_ttf.h>

#include <string>
#include <unordered_map>

namespace gnx::gfx {

// Design-space resolution; SDL logical size scales it to 720p/1080p output.
constexpr int kWidth = 1920;
constexpr int kHeight = 1080;

struct Color {
    Uint8 r, g, b, a = 255;
};

// Palette — "OLED premium" (docs-design/green-nx-redesign.dc.html, card 1a).
// These are the defaults; the style in use repaints them (App's apply_look).
struct Palette {
    Color bg{10, 13, 18};          // #0A0D12 global background
    Color bar{14, 17, 24};         // #0E1118 footer / header bands
    Color surface{22, 27, 36};     // #161B24 cards, rows, name plates
    Color surface_hi{33, 40, 54};  // #212836 focused surface / chips
    Color accent{16, 124, 16};     // #107C10 brand, active tabs, values
    Color on_accent{240, 243, 248};  // text and icons on an accent fill
    Color focus{47, 191, 47};      // #2FBF2F ONLY for the focus system
    Color text{240, 243, 248};     // #F0F3F8 primary text
    Color text_dim{152, 162, 179};  // #98A2B3 secondary text, hints
    Color warn{240, 180, 60};      // #F0B43C favorites, notices
    Color error{232, 104, 104};    // #E86868 errors
    Color chip{28, 34, 48};        // #1C2230 button chips, separators
    Color chip_edge{42, 50, 66};   // #2A3242 chip border
    Color faint{91, 100, 116};     // #5b6474 tertiary (counters, idle tabs)
};
inline Palette palette;

inline const Color& kBg = palette.bg;
inline const Color& kBar = palette.bar;
inline const Color& kSurface = palette.surface;
inline const Color& kSurfaceHi = palette.surface_hi;
inline const Color& kAccent = palette.accent;
inline const Color& kOnAccent = palette.on_accent;
inline const Color& kFocus = palette.focus;
inline const Color& kText = palette.text;
inline const Color& kTextDim = palette.text_dim;
inline const Color& kWarn = palette.warn;
inline const Color& kError = palette.error;
inline const Color& kChip = palette.chip;
inline const Color& kChipEdge = palette.chip_edge;
inline const Color& kFaint = palette.faint;

// XS 24 hints/captions · Note(S) 30 metadata/status · Body(M) 38 tabs/rows ·
// Title(L) 54 screen+game titles · Huge(XL) 100 sign-in code, logo.
enum class FontSize { Small = 0, Body, Title, Huge, Note };

class Gfx {
public:
    bool init();
    void shutdown();

    SDL_Renderer* renderer() { return renderer_; }
    SDL_Window* window() { return window_; }

    // Release the SDL window/renderer so deko3d can take over the single Switch
    // display during streaming; resume() rebuilds them afterwards. Cached
    // textures are destroyed with the renderer and regenerate on demand.
    void suspend();
    bool resume();

    void begin_frame();
    void end_frame();

    void fill(const SDL_Rect& rect, Color color);
    void frame(const SDL_Rect& rect, Color color, int thickness = 3);
    // Text draws return the rendered width.
    int text(const std::string& utf8, int x, int y, FontSize size, Color color);
    int text_centered(const std::string& utf8, int cx, int y, FontSize size,
                      Color color);
    int text_width(const std::string& utf8, FontSize size);

    // Text at any size in pixels, white (tint it when drawing), for the styles.
    // Cached like the rest; `ascent` is how far the baseline is from the top.
    SDL_Texture* sized_text(const std::string& utf8, int px, bool bold,
                            int* width, int* height, int* ascent);
    int sized_text_width(const std::string& utf8, int px, bool bold);

    SDL_Texture* texture_from_memory(const void* data, size_t size);
    void draw_texture(SDL_Texture* texture, const SDL_Rect& destination);

    // The app's logo: whole (made for 360 px), and a plain one for small sizes
    // (made for 44 px).
    void logo(const SDL_Rect& rect, Uint8 alpha = 255);
    void logo_small(const SDL_Rect& rect);

    // The text's font, for who draws on their own; to be closed by them.
    TTF_Font* open_font(int px);

    // Simple pulsing loading dot row.
    void spinner(int cx, int y, Uint32 ticks);

private:
    TTF_Font* font(FontSize size);
    SDL_Texture* render_text(const std::string& utf8, FontSize size,
                             Color color, int* width, int* height);
    bool create_window_renderer();  // window + renderer only (no subsystem init)

    SDL_Window* window_ = nullptr;
    SDL_Renderer* renderer_ = nullptr;
    TTF_Font* fonts_[5] = {};
    TTF_Font* sized_font(int px, bool bold);
    std::unordered_map<int, TTF_Font*> sized_fonts_;  // px * 2 + bold
    const void* font_data_ = nullptr;  // shared system font blob (not owned)
    size_t font_size_ = 0;

    struct CachedText {
        SDL_Texture* texture;
        int width, height;
        Uint32 last_used;
    };
    std::unordered_map<std::string, CachedText> text_cache_;
    void trim_text_cache();

    void drop_logo();
    SDL_Texture* logo_ = nullptr;
    SDL_Texture* logo_small_ = nullptr;
};

}  // namespace gnx::gfx
