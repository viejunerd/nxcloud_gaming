// The player's colours for the video: brightness, contrast, saturation and help
// for colour blindness. All of it goes into the conversion from YUV to RGB that
// is made anyway, so it costs nothing on screen.
#pragma once

namespace gnx {

// In steps from -2 to 2; 0 leaves the picture as it comes.
struct PictureLook {
    int brightness = 0, contrast = 0, saturation = 0;
    int vision = 0;  // 1: hard to see red, 2: green, 3: blue
    bool operator==(const PictureLook& o) const {
        return brightness == o.brightness && contrast == o.contrast &&
               saturation == o.saturation && vision == o.vision;
    }
};

// `matrix` (columns first) and `offset` as the video needs them, changed for
// `look`: rgb = matrix * (yuv - offset).
void apply_look(const PictureLook& look, float matrix[9], float offset[3]);

}  // namespace gnx
