#include "inventory.h"
#include <cctype>
#include <stdexcept>
#include <utility>

namespace {
// Older packs may store names in Latin-1 without an encoding declaration.
std::string utf8(const std::string &s) {
    unsigned remaining = 0;
    bool valid = true;
    for (unsigned char c : s) {
        if (remaining) {
            if ((c & 0xc0) != 0x80)
                valid = false;
            --remaining;
        } else if (c >= 128) {
            if (c < 194 || c > 244)
                valid = false;
            remaining = c < 224 ? 1 : c < 240 ? 2 : 3;
        }
    }
    if (valid && !remaining)
        return s;
    std::string out;
    for (unsigned char c : s) {
        if (c < 128)
            out += char(c);
        else {
            out += char(0xc0 | (c >> 6));
            out += char(0x80 | (c & 63));
        }
    }
    return out;
}

void assign(Song &song, const std::string &field, const std::string &value) {
    if (field == "name")
        song.name = utf8(value);
    else if (field == "artist")
        song.artist = utf8(value);
    else if (field == "album_name")
        song.album = utf8(value);
    else if (field == "year_released")
        song.year = value;
    else if (field == "song_id")
        song.id = value;
    else
        song.extra[field] = utf8(value);
}
} // namespace

std::vector<Song> parseDta(std::string text) {
    size_t pos = text.compare(0, 3, "\xef\xbb\xbf") == 0 ? 3 : 0;
    std::vector<Song> songs;
    Song song;
    int depth = 0;
    std::string field, nested;
    unsigned atoms = 0;
    while (pos < text.size()) {
        char c = text[pos++];
        if (std::isspace(static_cast<unsigned char>(c)) || c == '\0')
            continue;
        if (c == ';') {
            pos = text.find_first_of("\r\n", pos);
            continue;
        }
        if (c == '(') {
            ++depth;
            if (depth == 1)
                song = {};
            if (depth == 2) {
                atoms = 0;
                field.clear();
            }
            if (depth == 3)
                nested.clear();
            if (depth > 64)
                throw std::runtime_error("DTA nesting limit");
            continue;
        }
        if (c == ')') {
            if (depth == 0)
                throw std::runtime_error("unexpected closing parenthesis");
            if (--depth == 0 && !song.name.empty())
                songs.push_back(std::move(song));
            continue;
        }
        std::string atom;
        if (c == '"' || c == '\'') {
            while (pos < text.size() && text[pos] != c) {
                char ch = text[pos++];
                if (ch == '\\' && pos < text.size()) {
                    ch = text[pos++];
                    if (ch == 'q')
                        ch = '"';
                    else if (ch == 'n')
                        ch = '\n';
                }
                atom += ch;
            }
            if (pos == text.size())
                throw std::runtime_error("unterminated DTA string");
            ++pos;
        } else {
            size_t start = pos - 1;
            while (pos < text.size() && text[pos] != '(' && text[pos] != ')' && text[pos] != ';' &&
                   text[pos] != '\0' && !std::isspace(static_cast<unsigned char>(text[pos])))
                ++pos;
            atom = text.substr(start, pos - start);
        }
        // The nested (song (name ...)) identifies the audio path.
        if (depth == 1 && song.key.empty())
            song.key = atom;
        if (depth == 3 && (field == "rank" || field == "song")) {
            if (nested.empty())
                nested = atom;
            else if (field == "song" && nested == "name")
                song.audioPath = atom;
            else if (field == "rank" || nested == "vocal_parts")
                song.extra[field + "." + nested] = atom;
        }
        if (field == "song" && (depth == 3 || depth == 4) && atom != nested) {
            if (nested == "pans" && song.pans.size() < 256) song.pans.push_back(atom);
            if (nested == "vols" && song.vols.size() < 256) song.vols.push_back(atom);
        }
        if (depth == 2) {
            if (field == "preview" && atoms && atoms <= 2) song.preview.push_back(atom);
            if (atoms == 0)
                field = atom;
            if (atoms == 1)
                assign(song, field, atom);
            ++atoms;
        }
    }
    if (depth)
        throw std::runtime_error("unclosed DTA list");
    if (songs.empty())
        throw std::runtime_error("no named songs in songs.dta");
    return songs;
}
