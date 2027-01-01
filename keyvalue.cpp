#include "stdafx.h"

#include <unordered_map>
#include "keyvalue.h"

// for the atomic-replace rename in WriteToFile
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

constexpr auto SubkeyReserveCount = 8;

// for writing binary keyvalues
enum class BinaryCommand : uint8_t
{
    Subkey,
    String,
    Int,
    Float,
    Ptr,
    Wstring,
    Color,
    Uint64,
    CompiledIntByte,
    CompiledInt0,
    CompiledInt1,
    Terminate
};

class KeyValueParser
{
public:
    KeyValueParser(std::string_view str)
        : m_ptr{ str.begin() }
        , m_end{ str.end() }
        , m_lineNumber{ 1 }
    {
    }

    // skips whitespace, returns false on eof
    [[nodiscard]] bool NextToken()
    {
    start:
        while (true)
        {
            if (IsEndOfFile())
            {
                return false;
            }

            if (*m_ptr > ' ')
            {
                break;
            }

            if (*m_ptr == '\n')
            {
                m_lineNumber++;
            }

            m_ptr++;
        }

        // 7 Oct 2026: the reads below used to look one byte past the end of
        // the text in three cases: a lone '/' as the very last byte, a comment
        // with no newline after it, and a string with no closing quote. That
        // was harmless for a file read into a std::string (it always has a
        // spare zero byte) but not for text handed in as a view. Each one now
        // checks for the end of the text first; nothing else changes.
        if (m_ptr[0] != '/' || (m_end - m_ptr) < 2 || m_ptr[1] != '/')
        {
            return true;
        }

        m_ptr += 2;

        while (true)
        {
            if (IsEndOfFile())
            {
                return false;
            }

            if (*m_ptr == '\n')
            {
                break;
            }

            m_ptr++;
        }

        goto start;
    }

    std::string_view ParseString()
    {
        m_ptr++; // skip the start quote

        auto start = m_ptr;

        while (!IsEndOfFile() && *m_ptr != '"')
        {
            m_ptr++;
        }

        size_t length = m_ptr - start;

        if (!IsEndOfFile())
        {
            m_ptr++; // skip the end quote
        }

        return { &start[0], length };
    }

    char PeekCharacter() const
    {
        assert(!IsEndOfFile());
        return m_ptr[0];
    }

    void SkipCharacter()
    {
        assert(!IsEndOfFile());
        m_ptr++;
    }

private:
    bool IsEndOfFile() const { return m_ptr >= m_end; }

    std::string_view::const_iterator m_ptr;
    std::string_view::const_iterator m_end;

    // for error reports
    int m_lineNumber;
};

// FIXME: might want to move, now also used by appid.cpp.
std::string LoadFile(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f)
    {
        return {};
    }

    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);

    // 7 Oct 2026: ftell answers -1 when the size cannot be read (the path is
    // a folder, for one). That went straight into resize() as a huge number
    // and threw. It now counts as "could not read the file", like any other
    // failure here.
    if (size < 0)
    {
        fclose(f);
        return {};
    }

    std::string buffer;
    buffer.resize(size);
    long bytesRead = static_cast<long>(fread(buffer.data(), 1, size, f));

    fclose(f);

    if (bytesRead != size)
    {
        return {};
    }

    return buffer;
}

KeyValue::KeyValue(std::string_view name)
    : m_name{ name }
{
}

bool KeyValue::ParseFromFile(const char *path)
{
    const std::string data = LoadFile(path);
    return ParseFromString(data);
}

bool KeyValue::ParseFromString(std::string_view text)
{
    if (text.empty())
    {
        return false;
    }

    KeyValueParser parser{ text };
    return Parse(parser, 0);
}

// B4/4.9: replace `path` with `tempPath`, atomically where the platform can.
bool AtomicReplaceFile(const char *tempPath, const char *path)
{
#ifdef _WIN32
    if (!MoveFileExA(tempPath, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
    {
        remove(tempPath);
        return false;
    }
#else
    if (rename(tempPath, path) != 0)
    {
        remove(tempPath);
        return false;
    }
#endif

    return true;
}

bool KeyValue::WriteToFile(const char *path)
{
    // atomic replace: a crash mid-write must never leave a truncated file —
    // this is the inventory persistence path (B4)
    std::string tempPath = std::string{ path } + ".tmp";

    FILE *f = fopen(tempPath.c_str(), "wb");
    if (!f)
    {
        return false;
    }

    WriteToFile(f, 0);

    bool ok = (ferror(f) == 0);
    if (fclose(f) != 0)
    {
        ok = false;
    }

    if (!ok)
    {
        remove(tempPath.c_str());
        return false;
    }

    return AtomicReplaceFile(tempPath.c_str(), path);
}

static void BinaryWriteCommand(std::string &buffer, BinaryCommand cmd)
{
    buffer.append(1, static_cast<char>(cmd));
}

static void BinaryWriteString(std::string &buffer, std::string_view string)
{
    buffer.append(string);
    buffer.append(1, '\0');
}

// Writes the text file in Valve's binary form.
void KeyValue::BinaryWriteToString(std::string &buffer)
{
    for (KeyValue &subkey : m_subkeys)
    {
        if (subkey.m_string.empty() && subkey.m_subkeys.empty())
        {
            continue;
        }

        if (subkey.m_string.size())
        {
            BinaryWriteCommand(buffer, BinaryCommand::String);
            BinaryWriteString(buffer, subkey.m_name);
            BinaryWriteString(buffer, subkey.m_string);
        }
        else
        {
            BinaryWriteCommand(buffer, BinaryCommand::Subkey);
            BinaryWriteString(buffer, subkey.m_name);
            subkey.BinaryWriteToString(buffer);
        }
    }

    BinaryWriteCommand(buffer, BinaryCommand::Terminate);
}

bool KeyValue::Parse(KeyValueParser &parser, int depth)
{
    m_subkeys.reserve(SubkeyReserveCount);

    // P10: name -> position in m_subkeys, for THIS block and only while it is
    // being parsed.
    //
    // Finding a sibling used to be a linear scan of every sibling already
    // parsed, which is fine for a block with six keys and quadratic for one
    // with ten thousand. items_game.txt has three of the latter -- items, sticker_kits,
    // client_loot_lists -- and it is parsed on the GAME'S MAIN THREAD while
    // the player waits at a black screen: measured at ~100 ms for a 2.9 MB
    // stand-in here, and the shipping file is several times that.
    //
    // The keys are the parser's own views, which point into the file text and
    // stay valid for the whole parse. They deliberately do NOT point at
    // m_subkeys[i].m_name: that string moves when the vector grows, and for a
    // short name it lives inside the element itself, so such a view would
    // dangle the moment a block outgrew its reservation.
    //
    // Duplicate keys behave exactly as before -- first one wins, the second
    // merges into it -- because the map keeps the first position it saw.
    std::unordered_map<std::string_view, size_t> subkeyIndex;

    while (true)
    {
        if (!parser.NextToken())
        {
            // 4.10: end of input inside a block is a TRUNCATED file, not a
            // finished one. Accepting it parsed a cleanly cut inventory.txt as
            // a smaller inventory, and the GC's next write then made that
            // truncation authoritative. Only depth 0 may end here.
            if (depth > 0)
            {
                Platform::Print("KeyValue::Parse: unexpected end of file inside \"%s\", "
                    "treating the file as truncated\n", m_name.c_str());
                return false;
            }

            return true;
        }

        KeyValue *current;

        switch (parser.PeekCharacter())
        {
        case '"':
        {
            const std::string_view name = parser.ParseString();
            const auto existing = subkeyIndex.find(name);
            if (existing != subkeyIndex.end())
            {
                current = &m_subkeys[existing->second];
            }
            else
            {
                subkeyIndex.emplace(name, m_subkeys.size());
                current = &m_subkeys.emplace_back(name);
            }
            break;
        }

        case '}':
            parser.SkipCharacter();
            return true;

        default:
            return false;
        }

        if (!parser.NextToken())
        {
            return false;
        }

        switch (parser.PeekCharacter())
        {
        case '"':
            current->m_string = parser.ParseString();
            break;

        case '{':
            parser.SkipCharacter();
            if (!current->Parse(parser, depth + 1))
            {
                return false;
            }
            break;

        default:
            return false;
        }
    }
}


// Writes the values to a file as text, with the right indents.
void KeyValue::WriteToFile(FILE *f, int indent)
{
    if (indent)
    {
        fputs("\n", f);

        for (int i = 0; i < indent - 1; i++)
        {
            fputs("\t", f);
        }

        fputs("{\n", f);
    }

    for (KeyValue &subkey : m_subkeys)
    {
        if (subkey.m_string.empty() && subkey.m_subkeys.empty())
        {
            continue;
        }

        for (int i = 0; i < indent; i++)
        {
            fputs("\t", f);
        }

        if (subkey.m_string.size())
        {
            fprintf(f, "\"%s\"\t\t\"%s\"\n", subkey.m_name.c_str(), subkey.m_string.c_str());
        }
        else
        {
            fprintf(f, "\"%s\"", subkey.m_name.c_str());
            subkey.WriteToFile(f, indent + 1);
        }
    }

    if (indent)
    {
        for (int i = 0; i < indent - 1; i++)
        {
            fputs("	", f);
        }

        fputs("}\n", f);
    }
}

const KeyValue *KeyValue::GetSubkey(std::string_view name) const
{
    for (const KeyValue &subkey : m_subkeys)
    {
        if (subkey.m_name == name)
        {
            return &subkey;
        }
    }

    return nullptr;
}

std::string_view KeyValue::GetString(std::string_view name, std::string_view fallback) const
{
    const KeyValue *subkey = GetSubkey(name);
    if (!subkey)
    {
        return fallback;
    }

    return subkey->m_string;
}

KeyValue &KeyValue::AddSubkey(std::string_view name)
{
    return m_subkeys.emplace_back(name);
}

void KeyValue::AddString(std::string_view name, std::string_view value)
{
    KeyValue &subkey = AddSubkey(name);
    subkey.m_string = value;
}
