#pragma once

#include <string>

namespace tzh {

// Returns the application-level files directory (context.filesDir), the same
// directory the ArkTS launcher extracts game resources into.
std::string GetAppFilesDir();

// Locates the directory holding the extracted game data: the first directory
// under <filesDir>/game that contains "MAPS.dat" (search depth <= 4).
// Returns an empty string when resources are not installed.
std::string FindGameDir();

// Case-insensitive file lookup inside `dir`. Returns the full path of the
// first regular file whose lowercased name equals `lowerName`, or "".
std::string FindFileCi(const std::string& dir, const std::string& lowerName);

}  // namespace tzh
