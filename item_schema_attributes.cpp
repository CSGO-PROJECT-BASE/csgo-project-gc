// Reading and setting an item's attributes.
// Part of the class in item_schema.h; split out of item_schema.cpp on 19 Dec 2026.

#include "stdafx.h"
#include "item_schema.h"
#include "config.h"
#include "keyvalue.h"
#include "random.h"

#include <cstdio>  // M24: snprintf for the schema hash
#include <cstring> // strlen (sticker placement hash)

// Reads an attribute as a number with a fraction.
float ItemSchema::AttributeFloat(const CSOEconItemAttribute *attribute) const
{
    auto it = m_attributeInfo.find(attribute->def_index());
    if (it == m_attributeInfo.end())
    {
        assert(false);
        return 0;
    }

    // 7 Oct 2026: a number attribute is four bytes. The read below took four
    // bytes whatever the attribute really held, so one that arrived short
    // (a damaged file entry, a crafted message) was read past its end. A
    // short one now reads as 0, the same as an attribute that is not known.
    if (it->second.m_type != AttributeType::String && attribute->value_bytes().size() < sizeof(uint32_t))
    {
        return 0;
    }

    switch (it->second.m_type)
    {
    case AttributeType::Float:
        return *reinterpret_cast<const float *>(attribute->value_bytes().data());

    case AttributeType::Uint32:
        return *reinterpret_cast<const uint32_t *>(attribute->value_bytes().data());

    case AttributeType::String:
        return FromString<float>(attribute->value_bytes());

    default:
        assert(false);
        return 0;
    }
}

// Reads an attribute as a whole number.
uint32_t ItemSchema::AttributeUint32(const CSOEconItemAttribute *attribute) const
{
    auto it = m_attributeInfo.find(attribute->def_index());
    if (it == m_attributeInfo.end())
    {
        assert(false);
        return 0;
    }

    // 7 Oct 2026: a number attribute is four bytes. The read below took four
    // bytes whatever the attribute really held, so one that arrived short
    // (a damaged file entry, a crafted message) was read past its end. A
    // short one now reads as 0, the same as an attribute that is not known.
    if (it->second.m_type != AttributeType::String && attribute->value_bytes().size() < sizeof(uint32_t))
    {
        return 0;
    }

    switch (it->second.m_type)
    {
    case AttributeType::Float:
        return *reinterpret_cast<const float *>(attribute->value_bytes().data());

    case AttributeType::Uint32:
        return *reinterpret_cast<const uint32_t *>(attribute->value_bytes().data());

    case AttributeType::String:
        return FromString<uint32_t>(attribute->value_bytes());

    default:
        assert(false);
        return 0;
    }
}

// Reads an attribute as text.
std::string ItemSchema::AttributeString(const CSOEconItemAttribute *attribute) const
{
    auto it = m_attributeInfo.find(attribute->def_index());
    if (it == m_attributeInfo.end())
    {
        assert(false);
        return {};
    }

    // 7 Oct 2026: a number attribute is four bytes. The read below took four
    // bytes whatever the attribute really held, so one that arrived short
    // (a damaged file entry, a crafted message) was read past its end. A
    // short one now reads as nothing, the same as an attribute that is not known.
    if (it->second.m_type != AttributeType::String && attribute->value_bytes().size() < sizeof(uint32_t))
    {
        return {};
    }

    switch (it->second.m_type)
    {
    case AttributeType::Float:
        return std::to_string(*reinterpret_cast<const float *>(attribute->value_bytes().data()));

    case AttributeType::Uint32:
        return std::to_string(*reinterpret_cast<const uint32_t *>(attribute->value_bytes().data()));

    case AttributeType::String:
        return attribute->value_bytes();

    default:
        assert(false);
        return {};
    }
}

// Writes an attribute as a number with a fraction.
bool ItemSchema::SetAttributeFloat(CSOEconItemAttribute *attribute, float value) const
{
    auto it = m_attributeInfo.find(attribute->def_index());
    if (it == m_attributeInfo.end())
    {
        assert(false);
        return false;
    }

    switch (it->second.m_type)
    {
    case AttributeType::Float:
    {
        attribute->set_value_bytes(&value, sizeof(value));
        break;
    }

    case AttributeType::Uint32:
    {
        uint32_t convert = static_cast<uint32_t>(value);
        attribute->set_value_bytes(&convert, sizeof(convert));
        break;
    }

    case AttributeType::String:
    {
        std::string convert = std::to_string(value);
        attribute->set_value_bytes(std::move(convert));
        break;
    }

    default:
        assert(false);
        return false;
    }

    return true;
}

// Writes an attribute as a whole number.
bool ItemSchema::SetAttributeUint32(CSOEconItemAttribute *attribute, uint32_t value) const
{
    auto it = m_attributeInfo.find(attribute->def_index());
    if (it == m_attributeInfo.end())
    {
        assert(false);
        return false;
    }

    switch (it->second.m_type)
    {
    case AttributeType::Float:
    {
        float convert = static_cast<float>(value);
        attribute->set_value_bytes(&convert, sizeof(convert));
        break;
    }

    case AttributeType::Uint32:
    {
        attribute->set_value_bytes(&value, sizeof(value));
        break;
    }

    case AttributeType::String:
    {
        std::string convert = std::to_string(value);
        attribute->set_value_bytes(std::move(convert));
        break;
    }

    default:
        assert(false);
        return false;
    }

    return true;
}

// Writes an attribute as text.
bool ItemSchema::SetAttributeString(CSOEconItemAttribute *attribute, std::string_view value) const
{
    auto it = m_attributeInfo.find(attribute->def_index());
    if (it == m_attributeInfo.end())
    {
        assert(false);
        return false;
    }

    switch (it->second.m_type)
    {
    case AttributeType::Float:
    {
        float convert = FromString<float>(value);
        attribute->set_value_bytes(&convert, sizeof(convert));
        break;
    }

    case AttributeType::Uint32:
    {
        uint32_t convert = FromString<uint32_t>(value);
        attribute->set_value_bytes(&convert, sizeof(convert));
        break;
    }

    case AttributeType::String:
    {
        attribute->set_value_bytes(value.data(), value.size());
        break;
    }

    default:
        assert(false);
        return false;
    }

    return true;
}
