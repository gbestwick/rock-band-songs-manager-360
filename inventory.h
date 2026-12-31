#pragma once
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <string>
#include <vector>

constexpr unsigned maxDta = 16 * 1024 * 1024;
struct Song {
    std::string key, id, name, artist, album, year, audioPath;
    bool clearVorbis = false;
    std::map<std::string, std::string> extra;
};

std::vector<Song> parseDta(std::string text);
std::vector<Song> readPackage(std::ifstream &file, uint64_t start, uint64_t size, std::string &titleId);

using MemberReader = std::function<void(std::ifstream &, uint64_t, uint64_t, const std::string &)>;
bool scanArchive(const std::filesystem::path &path, const MemberReader &visit);
