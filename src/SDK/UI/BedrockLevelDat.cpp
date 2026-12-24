#include "BedrockLevelDat.hpp"

#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <limits>
#include <vector>

namespace mc::ui::detail
{
namespace
{
constexpr size_t kHeaderSize = 8;
constexpr size_t kMaxFileSize = 64 * 1024 * 1024;
constexpr int kMaxDepth = 64;

struct Tag
{
    uint8_t type = 0;
    std::string name;
    std::vector<uint8_t> bytes;
    uint8_t listType = 0;
    std::vector<Tag> children;
};

struct Reader
{
    const std::vector<uint8_t>& data;
    size_t pos = 0;

    bool take(void* out, size_t count)
    {
        if (count > data.size() - std::min(pos, data.size()))
            return false;
        if (count)
            std::memcpy(out, data.data() + pos, count);
        pos += count;
        return true;
    }

    bool u8(uint8_t& value) { return take(&value, sizeof(value)); }

    bool u16(uint16_t& value)
    {
        uint8_t b[2]{};
        if (!take(b, sizeof(b))) return false;
        value = static_cast<uint16_t>(b[0] | (static_cast<uint16_t>(b[1]) << 8));
        return true;
    }

    bool u32(uint32_t& value)
    {
        uint8_t b[4]{};
        if (!take(b, sizeof(b))) return false;
        value = static_cast<uint32_t>(b[0]) |
            (static_cast<uint32_t>(b[1]) << 8) |
            (static_cast<uint32_t>(b[2]) << 16) |
            (static_cast<uint32_t>(b[3]) << 24);
        return true;
    }

    bool string(std::string& value)
    {
        uint16_t length = 0;
        if (!u16(length) || length > 32767 || length > data.size() - pos)
            return false;
        value.assign(reinterpret_cast<const char*>(data.data() + pos), length);
        pos += length;
        return true;
    }

    bool payload(Tag& tag, int depth)
    {
        if (depth > kMaxDepth)
            return false;
        uint32_t length = 0;
        switch (tag.type)
        {
        case 1: return readBytes(tag, 1);
        case 2: return readBytes(tag, 2);
        case 3: case 5: return readBytes(tag, 4);
        case 4: case 6: return readBytes(tag, 8);
        case 7:
            if (!u32(length) || length > kMaxFileSize || length > data.size() - pos)
                return false;
            tag.bytes.resize(4 + length);
            std::memcpy(tag.bytes.data(), data.data() + pos - 4, 4 + length);
            pos += length;
            return true;
        case 8:
        {
            const size_t start = pos;
            std::string value;
            if (!string(value)) return false;
            tag.bytes.assign(data.begin() + start, data.begin() + pos);
            return true;
        }
        case 9:
        {
            int32_t count = 0;
            uint32_t rawCount = 0;
            if (!u8(tag.listType) || !u32(rawCount)) return false;
            count = static_cast<int32_t>(rawCount);
            if (count < 0 || count > 1000000 || tag.listType > 12)
                return false;
            tag.children.resize(static_cast<size_t>(count));
            for (Tag& child : tag.children)
            {
                child.type = tag.listType;
                if (child.type == 0 || !payload(child, depth + 1)) return false;
            }
            return true;
        }
        case 10:
            while (true)
            {
                Tag child;
                if (!u8(child.type)) return false;
                if (child.type == 0) return true;
                if (child.type > 12 || !string(child.name) ||
                    !payload(child, depth + 1)) return false;
                tag.children.push_back(std::move(child));
                if (tag.children.size() > 1000000) return false;
            }
        case 11: case 12:
        {
            if (!u32(length) || length > 1000000) return false;
            const uint64_t byteCount = static_cast<uint64_t>(length) *
                (tag.type == 11 ? 4u : 8u);
            if (byteCount > data.size() - pos) return false;
            tag.bytes.resize(4 + static_cast<size_t>(byteCount));
            std::memcpy(tag.bytes.data(), data.data() + pos - 4, tag.bytes.size());
            pos += static_cast<size_t>(byteCount);
            return true;
        }
        default: return false;
        }
    }

    bool readBytes(Tag& tag, size_t count)
    {
        const size_t start = pos;
        tag.bytes.resize(count);
        if (!take(tag.bytes.data(), count)) return false;
        (void)start;
        return true;
    }
};

void appendU8(std::vector<uint8_t>& out, uint8_t value) { out.push_back(value); }

void appendU16(std::vector<uint8_t>& out, uint16_t value)
{
    out.push_back(static_cast<uint8_t>(value));
    out.push_back(static_cast<uint8_t>(value >> 8));
}

void appendU32(std::vector<uint8_t>& out, uint32_t value)
{
    for (unsigned i = 0; i < 4; ++i)
        out.push_back(static_cast<uint8_t>(value >> (i * 8)));
}

bool appendString(std::vector<uint8_t>& out, const std::string& value)
{
    if (value.size() > std::numeric_limits<uint16_t>::max()) return false;
    appendU16(out, static_cast<uint16_t>(value.size()));
    out.insert(out.end(), value.begin(), value.end());
    return true;
}

bool serializePayload(const Tag& tag, std::vector<uint8_t>& out, int depth)
{
    if (depth > kMaxDepth) return false;
    switch (tag.type)
    {
    case 1: case 2: case 3: case 4: case 5: case 6:
        out.insert(out.end(), tag.bytes.begin(), tag.bytes.end());
        return true;
    case 7: case 8: case 11: case 12:
        out.insert(out.end(), tag.bytes.begin(), tag.bytes.end());
        return true;
    case 9:
        appendU8(out, tag.listType);
        if (tag.children.size() > static_cast<size_t>(std::numeric_limits<int32_t>::max())) return false;
        appendU32(out, static_cast<uint32_t>(tag.children.size()));
        for (const Tag& child : tag.children)
            if (child.type != tag.listType || !serializePayload(child, out, depth + 1))
                return false;
        return true;
    case 10:
        for (const Tag& child : tag.children)
        {
            appendU8(out, child.type);
            if (!appendString(out, child.name) || !serializePayload(child, out, depth + 1))
                return false;
        }
        appendU8(out, 0);
        return true;
    default: return false;
    }
}

Tag* find(Tag& compound, const char* name)
{
    for (Tag& child : compound.children)
        if (child.name == name) return &child;
    return nullptr;
}

bool readInt(const Tag* tag, int& value)
{
    if (!tag) return false;
    if (tag->type == 3 && tag->bytes.size() == 4)
    {
        const uint32_t u = static_cast<uint32_t>(tag->bytes[0]) |
            (static_cast<uint32_t>(tag->bytes[1]) << 8) |
            (static_cast<uint32_t>(tag->bytes[2]) << 16) |
            (static_cast<uint32_t>(tag->bytes[3]) << 24);
        value = static_cast<int32_t>(u);
        return true;
    }
    if (tag->type == 1 && tag->bytes.size() == 1)
    {
        value = static_cast<int8_t>(tag->bytes[0]);
        return true;
    }
    return false;
}

bool readByte(const Tag* tag, uint8_t& value)
{
    if (!tag || tag->type != 1 || tag->bytes.size() != 1) return false;
    value = tag->bytes[0];
    return true;
}

Tag intTag(const char* name, int value)
{
    Tag tag;
    tag.type = 3;
    tag.name = name;
    const uint32_t raw = static_cast<uint32_t>(value);
    tag.bytes = {static_cast<uint8_t>(raw), static_cast<uint8_t>(raw >> 8),
                 static_cast<uint8_t>(raw >> 16), static_cast<uint8_t>(raw >> 24)};
    return tag;
}

Tag byteTag(const char* name, uint8_t value)
{
    Tag tag;
    tag.type = 1;
    tag.name = name;
    tag.bytes = {value};
    return tag;
}

bool parseFile(const std::filesystem::path& path, uint32_t& headerVersion,
               std::string& rootName, Tag& root, std::vector<uint8_t>& original)
{
    std::ifstream file(path, std::ios::binary);
    if (!file) return false;
    original.assign(std::istreambuf_iterator<char>(file), {});
    if (original.size() < kHeaderSize + 3 || original.size() > kMaxFileSize)
        return false;
    Reader header{original};
    uint32_t payloadSize = 0;
    if (!header.u32(headerVersion) || !header.u32(payloadSize) ||
        payloadSize != original.size() - kHeaderSize)
        return false;
    Reader reader{original, kHeaderSize};
    uint8_t rootType = 0;
    if (!reader.u8(rootType) || rootType != 10 || !reader.string(rootName))
        return false;
    root.type = rootType;
    if (!reader.payload(root, 0) || reader.pos != original.size())
        return false;
    return true;
}

bool writeFileAtomic(const std::filesystem::path& path, uint32_t headerVersion,
                     const std::string& rootName, const Tag& root)
{
    std::vector<uint8_t> payload;
    appendU8(payload, 10);
    if (!appendString(payload, rootName) || !serializePayload(root, payload, 0) ||
        payload.size() > std::numeric_limits<uint32_t>::max())
        return false;
    std::vector<uint8_t> output;
    appendU32(output, headerVersion);
    appendU32(output, static_cast<uint32_t>(payload.size()));
    output.insert(output.end(), payload.begin(), payload.end());
    const std::filesystem::path temporary = path.wstring() + L".azyre.tmp";
    {
        std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
        if (!file) return false;
        file.write(reinterpret_cast<const char*>(output.data()),
                   static_cast<std::streamsize>(output.size()));
        if (!file) { std::error_code ec; std::filesystem::remove(temporary, ec); return false; }
    }
    return MoveFileExW(temporary.c_str(), path.c_str(),
        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
}
}

bool readLevelDatSettings(const std::filesystem::path& path,
                          LocalWorldSettings& settings)
{
    uint32_t version = 0;
    std::string rootName;
    Tag root;
    std::vector<uint8_t> original;
    if (!parseFile(path, version, rootName, root, original)) return false;
    int mode = 0;
    uint8_t daylight = 1;
    if (!readInt(find(root, "GameType"), mode))
        return false;
    if (const Tag* dayCycleTag = find(root, "dodaylightcycle"))
        if (!readByte(dayCycleTag, daylight)) return false;
    settings.gameMode = mode;
    settings.alwaysDay = daylight == 0;
    return true;
}

bool writeLevelDatSettings(const std::filesystem::path& path,
                           const LocalWorldSettings& settings)
{
    if (settings.gameMode < 0 || settings.gameMode > 1) return false;
    uint32_t version = 0;
    std::string rootName;
    Tag root;
    std::vector<uint8_t> original;
    if (!parseFile(path, version, rootName, root, original)) return false;

    Tag* gameType = find(root, "GameType");
    if (!gameType)
    {
        root.children.push_back(intTag("GameType", settings.gameMode));
    }
    else if (gameType->type == 3 && gameType->bytes.size() == 4)
    {
        const uint32_t raw = static_cast<uint32_t>(settings.gameMode);
        gameType->bytes = {static_cast<uint8_t>(raw), static_cast<uint8_t>(raw >> 8),
                           static_cast<uint8_t>(raw >> 16), static_cast<uint8_t>(raw >> 24)};
    }
    else if (gameType->type == 1 && gameType->bytes.size() == 1)
    {
        gameType->bytes[0] = static_cast<uint8_t>(settings.gameMode);
    }
    else return false;

    Tag* daylight = find(root, "dodaylightcycle");
    const uint8_t cycleEnabled = settings.alwaysDay ? 0 : 1;
    if (!daylight)
        root.children.push_back(byteTag("dodaylightcycle", cycleEnabled));
    else if (daylight->type == 1 && daylight->bytes.size() == 1)
        daylight->bytes[0] = cycleEnabled;
    else return false;

    return writeFileAtomic(path, version, rootName, root);
}
}
