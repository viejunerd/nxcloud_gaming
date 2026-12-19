// SPDX-License-Identifier: GPL-2.0-or-later

// The card as the style engine sees it (nx2-flow's menu/source/library.h, the part it uses). The engine names everything
// "/nx2-flow/..."; here that folder is the app's own, so a style made for nx2-flow finds its things under it.
#pragma once

#include <string>
#include <vector>

namespace Flow {

/// The folder "/nx2-flow" stands for.
void SetCardHome(std::string folder);
/// A path of the card as the C library takes it.
std::string OnCard(const std::string& card_path);

bool Exists(const std::string& card_path);
bool IsFolder(const std::string& card_path);
void MakeFolders(const std::string& card_path); // With every folder on the way.
/// The folders in a folder, by name; `files` too when it is given.
std::vector<std::string> ListFolders(const std::string& card_path, std::vector<std::string>* files = nullptr);

} // namespace Flow
