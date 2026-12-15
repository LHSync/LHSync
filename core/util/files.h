// Whole-file reads, atomic writes and the invalid-file rule.
#pragma once
#include <string>

namespace lhsync {

// Contents of path into out. false when the file cannot be opened or read.
bool ReadFile(const std::string &path, std::string &out);

// Writes text to <path>.tmp, then renames <path>.tmp over path. false on any failure; path is then unchanged.
bool WriteFileAtomic(const std::string &path, const std::string &text);

// <path>.invalid
std::string InvalidPath(const std::string &path);

// Renames path to <path>.invalid, replacing an existing <path>.invalid.
bool RenameInvalid(const std::string &path);

bool FileExists(const std::string &path);

}  // namespace lhsync
