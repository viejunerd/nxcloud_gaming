// SPDX-License-Identifier: GPL-2.0-or-later

// A style's pictures read from its files, as nx2-flow's menu/source/images.h declares them.
#pragma once

#include <string>
#include <vector>

#include "ui_views.h"

namespace Images {

/// A PNG, JPEG or WebP, its see-through parts kept, its longer side at most `max_side` pixels.
bool LoadPicture(const std::string& path, SwitchFrontend::Ui::Image& out, int max_side);
/// An animated GIF: each frame (at most 240), and how long each shows, in milliseconds.
bool LoadAnimation(const std::string& path, std::vector<SwitchFrontend::Ui::Image>& frames, std::vector<int>& delays_ms, int max_side);

} // namespace Images
