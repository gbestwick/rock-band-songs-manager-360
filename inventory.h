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
    std::vector<std::string> preview, pans, vols;
    bool clearVorbis = false;
    unsigned audioVersion = 0;
    std::map<std::string, std::string> extra;
};

std::vector<Song> parseDta(std::string text);
using AudioRead = std::function<void(unsigned, char *, unsigned)>;
using AudioVisitor = std::function<void(const Song &, unsigned, const AudioRead &)>;
std::vector<Song> readPackage(std::ifstream &file, uint64_t start, uint64_t size, std::string &titleId,
                              int track = -1, const AudioVisitor &play = {});

using MemberReader = std::function<void(std::ifstream &, uint64_t, uint64_t, const std::string &)>;
bool scanArchive(const std::filesystem::path &path, const MemberReader &visit,
                 const std::function<void()> &beforeRead = {});
