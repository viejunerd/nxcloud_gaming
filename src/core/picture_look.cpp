#include "picture_look.hpp"

#include <algorithm>

namespace gnx {

namespace {

struct Rows {
    float at[3][3];
};

Rows times(const Rows& a, const Rows& b) {
    Rows out{};
    for (int row = 0; row < 3; ++row)
        for (int column = 0; column < 3; ++column)
            for (int i = 0; i < 3; ++i)
                out.at[row][column] += a.at[row][i] * b.at[i][column];
    return out;
}

// What each kind of eye sees (Machado, Oliveira and Fernandes, 2009) and where
// what it misses is put instead, for it to see a difference.
constexpr Rows kSeen[3] = {
    {{{0.152286f, 1.052583f, -0.204868f},
      {0.114503f, 0.786281f, 0.099216f},
      {-0.003882f, -0.048116f, 1.051998f}}},
    {{{0.367322f, 0.860646f, -0.227968f},
      {0.280085f, 0.672501f, 0.047413f},
      {-0.011820f, 0.042940f, 0.968881f}}},
    {{{1.255528f, -0.076749f, -0.178779f},
      {-0.078411f, 0.930809f, 0.147602f},
      {0.004733f, 0.691367f, 0.303900f}}},
};
constexpr Rows kMoved[3] = {
    {{{0, 0, 0}, {0.7f, 1, 0}, {0.7f, 0, 1}}},
    {{{1, 0.7f, 0}, {0, 0, 0}, {0, 0.7f, 1}}},
    {{{1, 0, 0.7f}, {0, 1, 0.7f}, {0, 0, 0}}},
};

}  // namespace

void apply_look(const PictureLook& look, float matrix[9], float offset[3]) {
    static constexpr float kContrast[5] = {0.84f, 0.92f, 1.0f, 1.1f, 1.2f};
    static constexpr float kSaturation[5] = {0.6f, 0.8f, 1.0f, 1.2f, 1.4f};
    static constexpr float kBrightness = 0.05f;  // a step
    auto step = [](int value) { return std::clamp(value, -2, 2); };
    const float contrast = kContrast[step(look.contrast) + 2];
    const float much = kSaturation[step(look.saturation) + 2];

    // Saturation, away from or towards the grey that looks as bright.
    static constexpr float kLuma[3] = {0.2126f, 0.7152f, 0.0722f};
    Rows change{};
    for (int row = 0; row < 3; ++row)
        for (int column = 0; column < 3; ++column)
            change.at[row][column] =
                contrast * ((1 - much) * kLuma[column] +
                            (row == column ? much : 0.0f));
    if (look.vision >= 1 && look.vision <= 3) {
        const Rows& seen = kSeen[look.vision - 1];
        Rows missed{};
        for (int row = 0; row < 3; ++row)
            for (int column = 0; column < 3; ++column)
                missed.at[row][column] =
                    (row == column ? 1.0f : 0.0f) - seen.at[row][column];
        Rows help = times(kMoved[look.vision - 1], missed);
        for (int i = 0; i < 3; ++i) help.at[i][i] += 1.0f;
        change = times(help, change);
    }

    // What is to be added to every colour is a grey, and none of the above
    // changes a grey but the contrast: it can be taken from the luma instead.
    const float grey =
        0.5f * (1 - contrast) + kBrightness * step(look.brightness);
    offset[0] -= grey / (contrast * matrix[0]);

    Rows yuv{};
    for (int row = 0; row < 3; ++row)
        for (int column = 0; column < 3; ++column)
            yuv.at[row][column] = matrix[column * 3 + row];
    const Rows out = times(change, yuv);
    for (int row = 0; row < 3; ++row)
        for (int column = 0; column < 3; ++column)
            matrix[column * 3 + row] = out.at[row][column];
}

}  // namespace gnx
