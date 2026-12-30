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

struct Volume {
    std::ifstream& file;
    uint64_t start, length, base;
    unsigned copies, active;
    Block total;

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
            Byte data[4];
            read(offset(table + bank) + index * 24 + 20, data, 4);
            return big32(data);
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
};
}

std::vector<Song> readPackage(std::ifstream& file, uint64_t start, uint64_t size,
                              std::string& titleId) {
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

    std::set<Block> seen;
    for (unsigned i = 0; i < count; ++i) {
        if (!seen.insert(table).second) throw std::runtime_error("cyclic STFS directory");
        Byte entries[page];
        v.read(v.offset(v.physical(table)), entries, page);
        for (unsigned j = 0; j < page; j += 64) {
            auto p = entries + j;
            Byte flags = p[40];
            if ((flags & 0x80) || (flags & 63) != 9) continue;
            std::string name(reinterpret_cast<char*>(p), 9);
            for (char& c : name) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
            if (name == "songs.dta")
                return parseDta(v.contents(little24(p + 47), big32(p + 52), flags & 64));
        }
        if (i + 1 < count) table = v.next(table);
    }
    return {};
}
