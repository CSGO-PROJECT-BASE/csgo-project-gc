#include "demo_timeline.h"

#include <algorithm>
#include <cstring>
#include <map>
#include <set>
#include <unordered_map>

// The recording, briefly (same as plugin/tools/cs_watch_anon.py):
//   1072-byte header ("HL2DEMO"), then frames: command byte, int32 tick, byte
//   player slot. Packet frames (1 sign-on, 2 packet) carry 152 bytes of view
//   info and two int32 sequence numbers, then an int32 length and the packet:
//   a run of messages, each a varint type, a varint length and a protobuf
//   body. Frame 9 holds a bit-packed copy of every string table. The player
//   list is the "userinfo" string table: each entry is a 340-byte
//   player_info_t, big-endian.

namespace DemoTimeline
{
namespace
{
constexpr size_t kHeaderSize = 1072;
constexpr size_t kPlayerInfoSize = 340;
constexpr uint32_t kSuspectAccount = 100;
constexpr uint32_t kMaxFrame = 64u << 20;

constexpr int kSvcServerInfo = 8;
constexpr int kSvcCreateStringTable = 12;
constexpr int kSvcUpdateStringTable = 13;
constexpr int kSvcGameEvent = 25;
constexpr int kSvcGameEventList = 30;

// --- protobuf, just reading ------------------------------------------------

struct Field
{
    uint32_t number = 0;
    uint32_t wire = 0;
    uint64_t value = 0;           // varint, fixed32 and fixed64
    const uint8_t *data = nullptr; // length-delimited
    size_t size = 0;
};

bool ReadVarint(const uint8_t *&p, const uint8_t *end, uint64_t &out)
{
    out = 0;
    for (int shift = 0; shift < 70; shift += 7)
    {
        if (p >= end)
        {
            return false;
        }
        const uint8_t byte = *p++;
        out |= static_cast<uint64_t>(byte & 0x7F) << shift;
        if (!(byte & 0x80))
        {
            return true;
        }
    }
    return false;
}

class Fields
{
public:
    Fields(const uint8_t *data, size_t size) : m_p(data), m_end(data + size)
    {
    }

    bool Next(Field &field)
    {
        if (m_p >= m_end)
        {
            return false;
        }
        uint64_t tag;
        if (!ReadVarint(m_p, m_end, tag))
        {
            m_p = m_end;
            return false;
        }
        field = Field();
        field.number = static_cast<uint32_t>(tag >> 3);
        field.wire = static_cast<uint32_t>(tag & 7);
        switch (field.wire)
        {
        case 0:
            if (!ReadVarint(m_p, m_end, field.value))
            {
                m_p = m_end;
                return false;
            }
            return true;
        case 1:
        case 5:
        {
            const size_t width = field.wire == 1 ? 8 : 4;
            if (static_cast<size_t>(m_end - m_p) < width)
            {
                m_p = m_end;
                return false;
            }
            uint64_t value = 0;
            for (size_t i = 0; i < width; ++i)
            {
                value |= static_cast<uint64_t>(m_p[i]) << (8 * i);
            }
            field.value = value;
            m_p += width;
            return true;
        }
        case 2:
        {
            uint64_t length;
            if (!ReadVarint(m_p, m_end, length) || length > static_cast<uint64_t>(m_end - m_p))
            {
                m_p = m_end;
                return false;
            }
            field.data = m_p;
            field.size = static_cast<size_t>(length);
            m_p += length;
            return true;
        }
        default:
            m_p = m_end;
            return false;
        }
    }

private:
    const uint8_t *m_p;
    const uint8_t *m_end;
};

// --- Source's bit buffers (least significant bit first) ---------------------

class Bits
{
public:
    Bits(const uint8_t *data, size_t size) : m_data(data), m_bits(size * 8)
    {
    }

    bool Bit(uint32_t &out)
    {
        if (m_pos >= m_bits)
        {
            m_bad = true;
            out = 0;
            return false;
        }
        out = (m_data[m_pos >> 3] >> (m_pos & 7)) & 1;
        ++m_pos;
        return true;
    }

    uint32_t One()
    {
        uint32_t b;
        Bit(b);
        return b;
    }

    uint32_t UBits(int count)
    {
        uint32_t value = 0;
        for (int shift = 0; shift < count; ++shift)
        {
            value |= One() << shift;
        }
        return value;
    }

    std::string String(size_t limit)
    {
        std::string out;
        while (out.size() < limit && !m_bad)
        {
            const uint32_t byte = UBits(8);
            if (!byte)
            {
                break;
            }
            out.push_back(static_cast<char>(byte));
        }
        return out;
    }

    bool Bytes(size_t count, std::vector<uint8_t> &out)
    {
        out.clear();
        if (count * 8 > m_bits - std::min(m_bits, m_pos))
        {
            m_bad = true;
            return false;
        }
        out.reserve(count);
        for (size_t i = 0; i < count; ++i)
        {
            out.push_back(static_cast<uint8_t>(UBits(8)));
        }
        return true;
    }

    void Skip(size_t bits)
    {
        m_pos += bits;
        if (m_pos > m_bits)
        {
            m_bad = true;
        }
    }

    bool Bad() const
    {
        return m_bad;
    }

private:
    const uint8_t *m_data;
    size_t m_bits;
    size_t m_pos = 0;
    bool m_bad = false;
};

// --- what is collected --------------------------------------------------------

struct Player
{
    uint64_t xuid = 0;
    std::string name;
    bool bot = false;
};

struct Death
{
    int tick;
    int victim;
    int attacker;
    bool headshot;
};

struct EventKind
{
    std::string name;
    std::vector<std::pair<std::string, int>> keys; // name, type
};

uint32_t BigEndian32(const uint8_t *p)
{
    return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}

uint64_t BigEndian64(const uint8_t *p)
{
    return (uint64_t(BigEndian32(p)) << 32) | BigEndian32(p + 4);
}

std::string CString(const uint8_t *p, size_t size)
{
    size_t n = 0;
    while (n < size && p[n])
    {
        ++n;
    }
    return std::string(reinterpret_cast<const char *>(p), n);
}

struct Table
{
    std::string name;
    uint32_t maxEntries;
    uint32_t fixedSize;
    uint32_t sizeBits;
};

class Reader
{
public:
    explicit Reader(uint32_t ownAccount) : m_own(ownAccount)
    {
    }

    Result Run(FILE *file);

private:
    void Packet(const uint8_t *data, size_t size, int tick);
    void PlayerEntry(const std::vector<uint8_t> &info);
    void TableEntries(const uint8_t *data, size_t size, uint32_t count, const Table &table);
    void FrameTables(const uint8_t *data, size_t size);
    void EventList(const uint8_t *data, size_t size);
    void Event(const uint8_t *data, size_t size, int tick);

    uint32_t m_own;
    std::vector<Table> m_tables;
    std::unordered_map<int, Player> m_byUserId;
    std::map<int, EventKind> m_events;
    std::vector<Death> m_deaths;
    std::vector<int> m_roundStarts;
    int m_newMatch = -1;     // last begin_new_match
    int m_matchAnnounce = -1; // last round_announce_match_start
};

void Reader::PlayerEntry(const std::vector<uint8_t> &info)
{
    if (info.size() < kPlayerInfoSize || info[317]) // [317] is the GOTV camera
    {
        return;
    }
    const int userId = static_cast<int>(BigEndian32(info.data() + 144));
    Player &player = m_byUserId[userId];
    player.xuid = BigEndian64(info.data() + 8);
    player.name = CString(info.data() + 16, 128);
    player.bot = info[316] != 0;
}

// Reads one string table of a recording.
void Reader::TableEntries(const uint8_t *data, size_t size, uint32_t count, const Table &table)
{
    Bits bits(data, size);
    if (bits.One())
    {
        return; // dictionary encoding: recordings never use it
    }
    int entryBits = 0;
    while ((1u << (entryBits + 1)) <= table.maxEntries)
    {
        ++entryBits;
    }
    std::vector<std::string> history;
    std::vector<uint8_t> userData;
    for (uint32_t i = 0; i < count && !bits.Bad(); ++i)
    {
        if (!bits.One())
        {
            bits.UBits(entryBits);
        }
        std::string key;
        if (bits.One())
        {
            if (bits.One())
            {
                const uint32_t which = bits.UBits(5);
                const uint32_t keep = bits.UBits(5);
                if (which >= history.size())
                {
                    return;
                }
                key = history[which].substr(0, keep) + bits.String(4096);
            }
            else
            {
                key = bits.String(4096);
            }
        }
        if (bits.One())
        {
            if (table.fixedSize)
            {
                bits.Skip(table.sizeBits);
            }
            else
            {
                const uint32_t length = bits.UBits(14);
                if (!bits.Bytes(length, userData))
                {
                    return;
                }
                PlayerEntry(userData);
            }
        }
        history.push_back(key.substr(0, 32));
        if (history.size() > 32)
        {
            history.erase(history.begin());
        }
    }
}

// Reads all string tables of a full picture in a recording.
void Reader::FrameTables(const uint8_t *data, size_t size)
{
    Bits bits(data, size);
    const uint32_t tables = bits.UBits(8);
    std::vector<uint8_t> userData;
    for (uint32_t t = 0; t < tables && !bits.Bad(); ++t)
    {
        const std::string name = bits.String(256);
        const uint32_t count = bits.UBits(16);
        for (uint32_t i = 0; i < count && !bits.Bad(); ++i)
        {
            bits.String(4096);
            if (bits.One())
            {
                const uint32_t length = bits.UBits(16);
                if (!bits.Bytes(length, userData))
                {
                    return;
                }
                if (name == "userinfo")
                {
                    PlayerEntry(userData);
                }
            }
        }
        if (bits.One())
        {
            const uint32_t client = bits.UBits(16);
            for (uint32_t i = 0; i < client && !bits.Bad(); ++i)
            {
                bits.String(4096);
                if (bits.One())
                {
                    bits.Skip(static_cast<size_t>(bits.UBits(16)) * 8);
                }
            }
        }
    }
}

// Reads the list of event kinds a recording can hold.
void Reader::EventList(const uint8_t *data, size_t size)
{
    Fields list(data, size);
    Field descriptor;
    while (list.Next(descriptor))
    {
        if (descriptor.number != 1 || descriptor.wire != 2)
        {
            continue;
        }
        int id = -1;
        EventKind kind;
        Fields inner(descriptor.data, descriptor.size);
        Field f;
        while (inner.Next(f))
        {
            if (f.number == 1 && f.wire == 0)
            {
                id = static_cast<int>(f.value);
            }
            else if (f.number == 2 && f.wire == 2)
            {
                kind.name.assign(reinterpret_cast<const char *>(f.data), f.size);
            }
            else if (f.number == 3 && f.wire == 2)
            {
                std::string keyName;
                int keyType = 0;
                Fields key(f.data, f.size);
                Field k;
                while (key.Next(k))
                {
                    if (k.number == 1 && k.wire == 0)
                    {
                        keyType = static_cast<int>(k.value);
                    }
                    else if (k.number == 2 && k.wire == 2)
                    {
                        keyName.assign(reinterpret_cast<const char *>(k.data), k.size);
                    }
                }
                kind.keys.emplace_back(keyName, keyType);
            }
        }
        if (id >= 0)
        {
            m_events[id] = kind;
        }
    }
}

// Reads one event, such as a kill or a round start, and keeps the ones the
// replay bar shows.
void Reader::Event(const uint8_t *data, size_t size, int tick)
{
    Fields fields(data, size);
    Field f;
    int id = -1;
    // The key values, in the descriptor's order: each a key_t whose value
    // sits in field 4 (long), 5 (short), 6 (byte) or 7 (bool).
    std::vector<std::pair<const uint8_t *, size_t>> values;
    while (fields.Next(f))
    {
        if (f.number == 2 && f.wire == 0)
        {
            id = static_cast<int>(f.value);
        }
        else if (f.number == 3 && f.wire == 2)
        {
            values.emplace_back(f.data, f.size);
        }
    }
    const auto found = m_events.find(id);
    if (found == m_events.end())
    {
        return;
    }
    const EventKind &kind = found->second;
    if (kind.name == "round_start")
    {
        m_roundStarts.push_back(tick);
        return;
    }
    if (kind.name == "begin_new_match")
    {
        m_newMatch = tick;
        return;
    }
    if (kind.name == "round_announce_match_start")
    {
        m_matchAnnounce = tick;
        return;
    }
    if (kind.name != "player_death")
    {
        return;
    }
    Death death{ tick, -1, -1, false };
    for (size_t i = 0; i < kind.keys.size() && i < values.size(); ++i)
    {
        long long number = 0;
        Fields value(values[i].first, values[i].second);
        Field v;
        while (value.Next(v))
        {
            if (v.number >= 4 && v.number <= 7 && v.wire == 0)
            {
                number = static_cast<long long>(v.value);
            }
        }
        const std::string &key = kind.keys[i].first;
        if (key == "userid")
        {
            death.victim = static_cast<int>(number);
        }
        else if (key == "attacker")
        {
            death.attacker = static_cast<int>(number);
        }
        else if (key == "headshot")
        {
            death.headshot = number != 0;
        }
    }
    m_deaths.push_back(death);
}

// Reads one packet of a recording and picks the events out of it.
void Reader::Packet(const uint8_t *data, size_t size, int tick)
{
    const uint8_t *p = data;
    const uint8_t *end = data + size;
    while (p < end)
    {
        uint64_t type, length;
        if (!ReadVarint(p, end, type) || !ReadVarint(p, end, length) || length > static_cast<uint64_t>(end - p))
        {
            return;
        }
        const uint8_t *body = p;
        const size_t bodySize = static_cast<size_t>(length);
        p += bodySize;
        switch (static_cast<int>(type))
        {
        case kSvcServerInfo:
            m_tables.clear();
            break;
        case kSvcCreateStringTable:
        {
            Table table{ "", 0, 0, 0 };
            const uint8_t *strings = nullptr;
            size_t stringsSize = 0;
            uint32_t count = 0;
            Fields fields(body, bodySize);
            Field f;
            while (fields.Next(f))
            {
                if (f.number == 1 && f.wire == 2)
                {
                    table.name.assign(reinterpret_cast<const char *>(f.data), f.size);
                }
                else if (f.number == 2 && f.wire == 0)
                {
                    table.maxEntries = static_cast<uint32_t>(f.value);
                }
                else if (f.number == 3 && f.wire == 0)
                {
                    count = static_cast<uint32_t>(f.value);
                }
                else if (f.number == 4 && f.wire == 0)
                {
                    table.fixedSize = static_cast<uint32_t>(f.value);
                }
                else if (f.number == 6 && f.wire == 0)
                {
                    table.sizeBits = static_cast<uint32_t>(f.value);
                }
                else if (f.number == 8 && f.wire == 2)
                {
                    strings = f.data;
                    stringsSize = f.size;
                }
            }
            m_tables.push_back(table);
            if (table.name == "userinfo" && strings)
            {
                TableEntries(strings, stringsSize, count, table);
            }
            break;
        }
        case kSvcUpdateStringTable:
        {
            int id = -1;
            uint32_t count = 0;
            const uint8_t *strings = nullptr;
            size_t stringsSize = 0;
            Fields fields(body, bodySize);
            Field f;
            while (fields.Next(f))
            {
                if (f.number == 1 && f.wire == 0)
                {
                    id = static_cast<int>(f.value);
                }
                else if (f.number == 2 && f.wire == 0)
                {
                    count = static_cast<uint32_t>(f.value);
                }
                else if (f.number == 3 && f.wire == 2)
                {
                    strings = f.data;
                    stringsSize = f.size;
                }
            }
            if (id >= 0 && id < static_cast<int>(m_tables.size()) && m_tables[id].name == "userinfo" && strings)
            {
                TableEntries(strings, stringsSize, count, m_tables[id]);
            }
            break;
        }
        case kSvcGameEventList:
            EventList(body, bodySize);
            break;
        case kSvcGameEvent:
            Event(body, bodySize, tick);
            break;
        default:
            break;
        }
    }
}

bool ReadExactly(FILE *file, void *out, size_t size)
{
    return fread(out, 1, size, file) == size;
}

bool SkipBytes(FILE *file, long size)
{
    return size >= 0 && fseek(file, size, SEEK_CUR) == 0;
}

int32_t Int32(const uint8_t *p)
{
    int32_t v;
    memcpy(&v, p, 4);
    return v; // the file is little-endian, as are the PCs that read it
}

// Goes through a whole recording and returns its marks: rounds, kills and bomb.
Result Reader::Run(FILE *file)
{
    Result result;
    uint8_t header[kHeaderSize];
    if (!file || !ReadExactly(file, header, kHeaderSize) || memcmp(header, "HL2DEMO", 8) != 0)
    {
        result.error = "not a match recording";
        return result;
    }
    const std::string recorder = CString(header + 276, 260);
    float seconds;
    memcpy(&seconds, header + 1056, 4);
    const int headerTicks = Int32(header + 1060);

    std::vector<uint8_t> buffer;
    int lastTick = 0;
    bool stopped = false;
    while (!stopped)
    {
        uint8_t head[6];
        if (!ReadExactly(file, head, 6))
        {
            break; // cut off at the end, or the end
        }
        const int command = head[0];
        const int tick = Int32(head + 1);
        if (tick > lastTick && tick < (1 << 28))
        {
            lastTick = tick;
        }
        switch (command)
        {
        case 1:
        case 2:
        {
            uint8_t info[164];
            if (!ReadExactly(file, info, sizeof(info)))
            {
                stopped = true;
                break;
            }
            const int32_t length = Int32(info + 160);
            if (length < 0 || static_cast<uint32_t>(length) > kMaxFrame)
            {
                stopped = true;
                break;
            }
            buffer.resize(static_cast<size_t>(length));
            if (length && !ReadExactly(file, buffer.data(), buffer.size()))
            {
                stopped = true;
                break;
            }
            Packet(buffer.data(), buffer.size(), tick);
            break;
        }
        case 3:
            break;
        case 7:
            stopped = true;
            break;
        case 4:
        case 6:
        case 9:
        {
            uint8_t raw[4];
            if (!ReadExactly(file, raw, 4))
            {
                stopped = true;
                break;
            }
            const int32_t length = Int32(raw);
            if (length < 0 || static_cast<uint32_t>(length) > kMaxFrame)
            {
                stopped = true;
                break;
            }
            if (command == 9)
            {
                buffer.resize(static_cast<size_t>(length));
                if (length && !ReadExactly(file, buffer.data(), buffer.size()))
                {
                    stopped = true;
                    break;
                }
                FrameTables(buffer.data(), buffer.size());
            }
            else if (!SkipBytes(file, length))
            {
                stopped = true;
            }
            break;
        }
        case 5:
        case 8:
        {
            uint8_t raw[8];
            if (!ReadExactly(file, raw, 8))
            {
                stopped = true;
                break;
            }
            const int32_t length = Int32(raw + 4);
            if (length < 0 || static_cast<uint32_t>(length) > kMaxFrame || !SkipBytes(file, length))
            {
                stopped = true;
            }
            break;
        }
        default:
            stopped = true; // not a frame this game writes: stop here
            break;
        }
    }

    result.totalTicks = headerTicks > 0 ? headerTicks : lastTick;
    result.seconds = seconds;
    if (result.totalTicks <= 0)
    {
        result.error = "the recording has no length";
        return result;
    }

    // Where the match proper starts: the first round start after the last
    // restart (begin_new_match comes as the restart is called, a few seconds
    // before its round starts), else after the last "match is live" notice
    // (less 3 seconds: it can come just after its round started), else the
    // first round start. Warm-up kills and rounds before it are left off.
    const double rate = seconds > 1 ? result.totalTicks / static_cast<double>(seconds) : 64.0;
    int matchStart = m_newMatch >= 0 ? m_newMatch
                     : m_matchAnnounce >= 0 ? m_matchAnnounce - static_cast<int>(3 * rate)
                                           : 0;
    for (const int tick : m_roundStarts)
    {
        if (tick >= matchStart)
        {
            matchStart = tick;
            break;
        }
    }

    // Whose kills and deaths.
    std::set<int> focusIds;
    auto pick = [&](auto fits) {
        for (const auto &entry : m_byUserId)
        {
            if (fits(entry.second))
            {
                focusIds.insert(entry.first);
            }
        }
        return !focusIds.empty();
    };
    if (pick([](const Player &p) { return !p.bot && (p.xuid >> 56) == 4 && uint32_t(p.xuid) == kSuspectAccount; }))
    {
        result.focus = Focus::Suspect;
    }
    else if (m_own && pick([&](const Player &p) { return !p.bot && (p.xuid >> 56) == 1 && uint32_t(p.xuid) == m_own; }))
    {
        result.focus = Focus::Own;
    }
    else if (!recorder.empty() && recorder != "GOTV Demo" &&
             pick([&](const Player &p) { return !p.bot && p.name == recorder; }))
    {
        result.focus = Focus::Recorder;
    }

    for (const int tick : m_roundStarts)
    {
        if (tick >= matchStart)
        {
            result.marks.push_back(Mark{ 'R', tick });
        }
    }
    for (const Death &death : m_deaths)
    {
        if (death.tick < matchStart || focusIds.empty())
        {
            continue;
        }
        if (focusIds.count(death.victim))
        {
            result.marks.push_back(Mark{ 'D', death.tick });
        }
        else if (focusIds.count(death.attacker))
        {
            result.marks.push_back(Mark{ death.headshot ? 'H' : 'K', death.tick });
        }
    }
    std::stable_sort(result.marks.begin(), result.marks.end(),
                     [](const Mark &a, const Mark &b) { return a.tick < b.tick; });
    result.ok = true;
    return result;
}
} // namespace

Result Read(FILE *file, uint32_t ownAccount)
{
    Reader reader(ownAccount);
    return reader.Run(file);
}

// The cvar texts. [0] is "<serial>|<slots after it>|<focus letter n s o r>";
// then the marks, each a letter and four digits: the place on the timeline in
// ten-thousandths (0000 to 9999).
std::vector<std::string> Encode(const Result &result, unsigned serial, size_t maxSlots, size_t perSlot)
{
    std::vector<std::string> slots;
    if (!result.ok || maxSlots < 2 || perSlot < 5)
    {
        return slots;
    }
    const char focus = result.focus == Focus::Suspect ? 's'
                       : result.focus == Focus::Own   ? 'o'
                       : result.focus == Focus::Recorder ? 'r'
                                                         : 'n';
    std::string current;
    for (const Mark &mark : result.marks)
    {
        long long place = static_cast<long long>(mark.tick) * 10000 / result.totalTicks;
        place = std::max(0LL, std::min(9999LL, place));
        char item[8];
        snprintf(item, sizeof(item), "%c%04d", mark.kind, static_cast<int>(place));
        if (current.size() + 5 > perSlot)
        {
            if (slots.size() + 2 > maxSlots)
            {
                break; // full: the rest are left off
            }
            slots.push_back(current);
            current.clear();
        }
        current += item;
    }
    if (!current.empty() && slots.size() + 2 <= maxSlots)
    {
        slots.push_back(current);
    }
    slots.insert(slots.begin(), std::to_string(serial) + "|" + std::to_string(slots.size()) + "|" + focus);
    return slots;
}
} // namespace DemoTimeline
