#include "GameDir.h"

#include <AbilityKit/ability_runtime/application_context.h>

#include <algorithm>
#include <cctype>
#include <climits>
#include <cstdint>
#include <filesystem>
#include <vector>

namespace tzh {
namespace {

namespace fsns = std::filesystem;

std::string ToLower(const std::string& s) {
  std::string out = s;
  std::transform(out.begin(), out.end(), out.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return out;
}

// A candidate directory counts as the game dir when it directly contains
// the main map database or the system sprite archive.
bool IsGameDir(const fsns::path& dir) {
  std::error_code ec;
  if (!fsns::is_directory(dir, ec)) {
    return false;
  }
  for (const auto& entry : fsns::directory_iterator(dir, ec)) {
    if (!entry.is_regular_file(ec)) {
      continue;
    }
    const std::string name = ToLower(entry.path().filename().string());
    if (name == "maps.dat" || name == "all_sys.tsw") {
      return true;
    }
  }
  return false;
}

}  // namespace

std::string GetAppFilesDir() {
  char filesDirBuffer[PATH_MAX] = {0};
  int32_t filesDirLength = 0;
  if (OH_AbilityRuntime_ApplicationContextGetFilesDir(
          filesDirBuffer, static_cast<int32_t>(sizeof(filesDirBuffer)),
          &filesDirLength) == ABILITY_RUNTIME_ERROR_CODE_NO_ERROR) {
    return std::string(filesDirBuffer);
  }
  return std::string();
}

std::string FindGameDir() {
  const std::string filesDir = GetAppFilesDir();
  if (filesDir.empty()) {
    return std::string();
  }
  const fsns::path root = fsns::path(filesDir) / "game";
  std::error_code ec;
  if (!fsns::is_directory(root, ec)) {
    return std::string();
  }

  // Fast paths matching the known layouts of the 2.03 HDD archive.
  const fsns::path candidates[] = {
      root / "swd3e",
      root / "MAINDIR" / "swd3e",
      root / "maindir" / "swd3e",
      root,
  };
  for (const auto& c : candidates) {
    if (IsGameDir(c)) {
      return c.string();
    }
  }

  // Bounded breadth-first search for nested layouts.
  std::vector<std::pair<fsns::path, int>> queue;
  queue.emplace_back(root, 0);
  while (!queue.empty()) {
    const auto [dir, depth] = queue.back();
    queue.pop_back();
    if (depth >= 4) {
      continue;
    }
    std::error_code iterEc;
    for (const auto& entry : fsns::directory_iterator(dir, iterEc)) {
      if (!entry.is_directory(iterEc)) {
        continue;
      }
      const fsns::path sub = entry.path();
      if (IsGameDir(sub)) {
        return sub.string();
      }
      queue.emplace_back(sub, depth + 1);
    }
  }
  return std::string();
}

std::string FindFileCi(const std::string& dir, const std::string& lowerName) {
  std::error_code ec;
  if (!fsns::is_directory(dir, ec)) {
    return std::string();
  }
  const std::string want = ToLower(lowerName);
  for (const auto& entry : fsns::directory_iterator(dir, ec)) {
    if (!entry.is_regular_file(ec)) {
      continue;
    }
    if (ToLower(entry.path().filename().string()) == want) {
      return entry.path().string();
    }
  }
  return std::string();
}

}  // namespace tzh
