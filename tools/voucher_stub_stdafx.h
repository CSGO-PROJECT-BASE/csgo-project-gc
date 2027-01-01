#pragma once
// Stand-in for the shipping stdafx.h when voucher.cpp is compiled on its own.
//
// The real one pulls in the generated protobuf headers; voucher.cpp needs
// exactly one message out of them (CSOEconItem, read-only) and nothing else,
// so this carries the standard library it uses plus a minimal stand-in for
// that message. It is a TEST fixture: if voucher.cpp ever starts needing more
// of the protobuf API, this fails to compile rather than quietly testing a
// different translation unit.
#include <assert.h>

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

// The read-only slice of CSOEconItem that Voucher::EntryFromItem uses. Field
// names and types match the generated class exactly, so the code under test
// is compiled unmodified.
class CSOEconItemAttribute
{
public:
    uint32_t def_index() const { return m_defIndex; }
    const std::string &value_bytes() const { return m_valueBytes; }

    void set_def_index(uint32_t value) { m_defIndex = value; }
    void set_value_bytes(const void *data, size_t size)
    {
        m_valueBytes.assign(static_cast<const char *>(data), size);
    }

private:
    uint32_t m_defIndex{};
    std::string m_valueBytes;
};

class CSOEconItem
{
public:
    uint32_t def_index() const { return m_defIndex; }
    const std::string &custom_name() const { return m_customName; }
    const std::vector<CSOEconItemAttribute> &attribute() const { return m_attributes; }

    void set_def_index(uint32_t value) { m_defIndex = value; }
    void set_custom_name(std::string value) { m_customName = std::move(value); }
    CSOEconItemAttribute *add_attribute()
    {
        m_attributes.emplace_back();
        return &m_attributes.back();
    }

private:
    uint32_t m_defIndex{};
    std::string m_customName;
    std::vector<CSOEconItemAttribute> m_attributes;
};
