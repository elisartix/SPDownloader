#pragma once

#include "common.h"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace spdl::util {

std::string humanSize(uint64_t bytes);
std::string formatDuration(double seconds);
std::string formatPercent(double ratio);
std::string toLower(std::string s);
std::string trim(std::string s);
std::vector<std::string> split(const std::string& s, char delim);
std::string joinPath(const std::string& a, const std::string& b);
std::filesystem::path appDataDirectory();

uint64_t nowMs();
double monotonicSeconds();
std::string uuid4();

bool fileExists(const std::string& path);
uint64_t fileSize(const std::string& path);
uint64_t freeSpace(const std::string& path);
void ensureDir(const std::string& path);
void removeFile(const std::string& path);

std::string readFile(const std::string& path);
void writeFile(const std::string& path, const std::string& data);

std::string hex(const uint8_t* data, size_t size);
inline std::string hex(const Bytes& b) { return hex(b.data(), b.size()); }
Bytes unhex(const std::string& s);

// Parses specs like "1-5,9,20-42" against [1, max]. Returns a selected mask of
// size max+1 (index 0 unused).
std::vector<bool> parseChunkSpec(const std::string& spec, int maxChunk);

} // namespace spdl::util
