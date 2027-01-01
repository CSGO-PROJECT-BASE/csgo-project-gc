// Reads and writes Valve's text files (config.txt, inventory.txt,
// items_game.txt). This file lists what other files may use from keyvalue.cpp.

#pragma once

#include "platform.h" // Platform::Print in FromString

class KeyValueParser;

// not really the right place for this...
template<typename T>
inline T FromString(std::string_view string)
{
    T value{};
    std::from_chars_result result = std::from_chars(string.data(), string.data() + string.size(), value);
    if (result.ec != std::errc{})
    {
        // A4: a silent 0 here severed item identities in Release (out-of-range
        // file keys became key 0); only reached for present-but-malformed
        // values, missing keys take the GetNumber fallback path
        Platform::Print("FromString: failed to parse '%.*s'\n",
            static_cast<int>(string.size()), string.data());
        assert(false);
        return 0;
    }

    return value;
}

#if defined(__APPLE__)
// can't do from_chars with floats on macos...
template<>
inline float FromString(std::string_view string)
{
    std::string temp{ string }; // should fit the short string buffer
    return strtof(temp.c_str(), nullptr);
}
#endif

template<>
inline bool FromString(std::string_view string)
{
    return FromString<int>(string) ? true : false;
}

// B4/4.9: replace `path` with `tempPath`, atomically where the platform can.
// Lives here because this is where the inventory write already did it; the ack
// and seq sidecars now use the same primitive instead of truncating in place.
// On failure the temp file is removed and `path` is left exactly as it was.
bool AtomicReplaceFile(const char *tempPath, const char *path);

class KeyValue
{
public:
    explicit KeyValue(std::string_view name);

    bool ParseFromFile(const char *path);
    // Same as ParseFromFile, for text the caller has already read (the item
    // schema reads items_game.txt once and both hashes and parses it). Empty
    // text fails, exactly as an empty or missing file does.
    bool ParseFromString(std::string_view text);
    bool WriteToFile(const char *path);

    void BinaryWriteToString(std::string &buffer);

    std::string_view Name() const { return m_name; }
    size_t SubkeyCount() const { return m_subkeys.size(); }
    std::string_view String() const { return m_string; }

    // range based for loops for subkeys
    const KeyValue *begin() const { return m_subkeys.data(); }
    const KeyValue *end() const { return m_subkeys.data() + m_subkeys.size(); }

    // parsing helpers
    const KeyValue *GetSubkey(std::string_view name) const;
    std::string_view GetString(std::string_view name, std::string_view fallback = {}) const;

    // writing helpers
    KeyValue &AddSubkey(std::string_view name);
    void AddString(std::string_view name, std::string_view value);

    // template helpers for parsing/writing integers/floats

    template<typename T>
    T GetNumber(std::string_view name, T fallback = 0) const
    {
        const KeyValue *subkey = GetSubkey(name);
        if (!subkey)
        {
            return fallback;
        }

        if constexpr (std::is_enum<T>::value)
        {
            return static_cast<T>(FromString<typename std::underlying_type<T>::type>(subkey->m_string));
        }
        else
        {
            return FromString<T>(subkey->m_string);
        }
    }

    template<typename T>
    void AddNumber(std::string_view name, T value)
    {
        KeyValue &subkey = AddSubkey(name);
        subkey.m_string = std::to_string(value);
    }

private:
    // 4.10: `depth` is what makes a truncated file a parse FAILURE. End of
    // input is a legitimate end of document only at depth 0; anywhere inside a
    // block it means the file was cut, and returning true there handed the
    // caller a silently smaller inventory that the next write made permanent.
    bool Parse(KeyValueParser &parser, int depth);
    void WriteToFile(FILE *f, int indent);

    std::string m_name;

    // we could stick these into a variant and save a couple
    // of bytes but don't to keep things simple
    std::vector<KeyValue> m_subkeys;
    std::string m_string;
};

// FIXME: might want to move, now also used by appid.cpp
std::string LoadFile(const char *path);
