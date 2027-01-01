#include "inventory.h"
#include <algorithm>
#include <cstdint>
#include <set>
#include <stdexcept>

namespace {
using Byte = unsigned char;
using Block = uint32_t;
constexpr unsigned page = 4096, fan = 170, span = fan * fan;

Block little24(const Byte* p) {
    return p[0] | (p[1] << 8) | (p[2] << 16);
}
Block big32(const Byte* p) {
    return (Block(p[0]) << 24) | (p[1] << 16) | (p[2] << 8) | p[3];
}

std::string lower(std::string path) {
    for (char &c : path)
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return path;
}

struct Volume {
    std::ifstream& file;
    uint64_t start, length, base;
    unsigned copies, active;
    Block total;
    Block cachedTable = ~Block(0);
    Byte allocation[page];

    void read(uint64_t offset, void* out, size_t size) {
        if (offset > length || size > length - offset)
            throw std::runtime_error("STFS read outside package");
        if (!file.seekg(start + offset).read(static_cast<char*>(out), size))
            throw std::runtime_error("short STFS read");
    }

    // Each group starts with its allocation table, with upper levels interleaved.
    Block physical(Block n) const {
        if (n >= total) throw std::runtime_error("invalid STFS block");
        Block tables = 1 + n / fan;
        if (n >= fan) tables += 1 + n / span;
        if (n >= span) ++tables;
        return n + copies * tables;
    }

    uint64_t offset(Block block) const { return base + uint64_t(block) * page; }

    Block next(Block n) {
        unsigned bank = copies == 1 ? 0 : active;
        auto entry = [&](Block table, unsigned index) {
            if (cachedTable != table + bank) {
                read(offset(table + bank), allocation, page);
                cachedTable = table + bank;
            }
            return big32(allocation + index * 24 + 20);
        };
        if (copies == 2 && total > fan) {
            const Block level2 = span + (fan + 1) * copies;
            if (total > span) bank = (entry(level2, n / span) >> 30) & 1;
            Block level1 = n < span ? fan + copies : (n / span) * level2 + copies;
            bank = (entry(level1, (n / fan) % fan) >> 30) & 1;
        }
        return entry(physical(n - n % fan) - copies, n % fan) & 0xffffff;
    }

    std::string contents(Block n, unsigned size, bool consecutive) {
        if (!size || size > maxDta) throw std::runtime_error("invalid songs.dta size");
        std::string text(size, '\0');
        std::set<Block> seen;
        for (unsigned i = 0; i < size; i += page) {
            if (!seen.insert(n).second) throw std::runtime_error("cyclic STFS file");
            read(offset(physical(n)), text.data() + i, std::min(page, size - i));
            if (size - i > page) n = consecutive ? n + 1 : next(n);
        }
        return text;
    }

    unsigned vorbisOffset(Block block, unsigned size, bool consecutive) {
        if (size < 64) return 0;
        Byte header[8];
        read(offset(physical(block)), header, sizeof header);
        if (big32(header) != 0x0a000000 || header[7]) return 0;
        const auto pos = little24(header + 4);
        // Only inspect a bounded prefix, never load a full audio track into memory.
        if (pos < 20 || pos > 65536 || pos + 58 > size) return 0;
        auto data = contents(block, pos + 58, consecutive);
        return data.compare(pos, 6, "OggS\0\2", 6) == 0 && data[pos + 26] == 1 &&
               data[pos + 27] == 30 && data.compare(pos + 28, 7, "\1vorbis") == 0 &&
               data[pos + 39] != 0 ? pos : 0;
    }
};
}

std::vector<Song> readPackage(std::ifstream& file, uint64_t start, uint64_t size,
                              std::string& titleId, int track, const AudioVisitor &play) {
    Byte header[0x3ad];
    Volume v{file, start, size, 0, 0, 0, 0};
    v.read(0, header, sizeof header);
    if (big32(header + 0x3a9) != 0) return {}; // SVOD
    constexpr char hex[] = "0123456789ABCDEF";
    for (int i = 0x360; i < 0x364; ++i) {
        titleId += hex[header[i] >> 4];
        titleId += hex[header[i] & 15];
    }
    v.base = (uint64_t(big32(header + 0x340)) + page - 1) / page * page;
    const auto d = header + 0x379;
    v.copies = 2 - (d[2] & 1);
    v.active = (d[2] >> 1) & 1;
    v.total = big32(d + 28);
    unsigned count = d[3] | (d[4] << 8);
    Block table = little24(d + 5);
    if (v.base < page || !count || count > v.total || v.total > span * fan)
        throw std::runtime_error("invalid STFS descriptor");

    struct Entry { Block block; unsigned size; bool consecutive; };
    std::map<unsigned, std::string> folders{{0xffff, ""}};
    std::map<std::string, Entry> audio;
    std::vector<Song> songs;
    std::set<Block> seen;
    try {
        for (unsigned i = 0; i < count; ++i) {
            if (!seen.insert(table).second) throw std::runtime_error("cyclic STFS directory");
            Byte entries[page];
            v.read(v.offset(v.physical(table)), entries, page);
            for (unsigned j = 0; j < page; j += 64) {
                auto p = entries + j;
                unsigned length = p[40] & 63;
                if (!length || length > 40) continue;
                auto name = lower(std::string(reinterpret_cast<char*>(p), length));
                auto parent = folders.find((p[50] << 8) | p[51]);
                if (p[40] & 0x80) {
                    if (parent != folders.end() && parent->second.size() < 1024)
                        folders[i * 64 + j / 64] = parent->second + name + "/";
                    continue;
                }
                Entry e{little24(p + 47), big32(p + 52), bool(p[40] & 64)};
                if (name == "songs.dta" && songs.empty())
                    songs = parseDta(v.contents(e.block, e.size, e.consecutive));
                if (parent != folders.end() && name.size() > 5 && name.compare(name.size()-5, 5, ".mogg") == 0)
                    audio[parent->second + name] = e;
            }
            if (i + 1 < count) table = v.next(table);
        }
    } catch (const std::runtime_error &) {
        if (songs.empty()) throw;
        // Optional audio inspection must not discard readable metadata.
        file.clear();
        return songs;
    }
    for (int i = 0; i < int(songs.size()); ++i) {
        if (play && i != track) continue;
        auto &song = songs[i];
        auto it = audio.find(lower(song.audioPath) + ".mogg");
        if (it == audio.end()) continue;
        const auto &e = it->second;
        Byte version[4];
        try {
            v.read(v.offset(v.physical(e.block)), version, 4);
            song.audioVersion = version[0] | (version[1] << 8) | (version[2] << 16) | (version[3] << 24);
        } catch (const std::runtime_error &) {
            file.clear();
            continue;
        }
        unsigned skip = 0;
        try {
            skip = v.vorbisOffset(e.block, e.size, e.consecutive);
        } catch (const std::runtime_error &) {
            file.clear();
        }
        song.clearVorbis = skip != 0;
        if (!play || (!skip && (song.audioVersion < 15 || song.audioVersion > 16))) continue;

        // Vorbis seeks to the end for duration. Remember fragmented blocks for later seeks.
        std::vector<Block> chain{e.block};
        std::set<Block> visited{e.block};
        auto physical = [&](unsigned index) {
            if (e.consecutive) return v.physical(e.block + index);
            while (index >= chain.size()) {
                auto next = v.next(chain.back());
                if (!visited.insert(next).second) throw std::runtime_error("cyclic audio file");
                chain.push_back(next);
            }
            return v.physical(chain[index]);
        };
        play(song, e.size - skip, [&](unsigned pos, char *out, unsigned length) {
            if (pos > e.size - skip || length > e.size - skip - pos)
                throw std::runtime_error("Audio read outside package");
            pos += skip;
            while (length) {
                auto block = physical(pos / page);
                unsigned count = std::min(length, page - pos % page);
                while (count < length && physical((pos + count) / page) == block + (pos % page + count) / page)
                    count += std::min(page, length - count);
                v.read(v.offset(block) + pos % page, out, count);
                out += count;
                pos += count;
                length -= count;
            }
        });
    }
    return songs;
}
