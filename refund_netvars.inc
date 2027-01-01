// Part of refund.cpp: Finding the game's networked values (send tables)
// Not built on its own: refund.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
//-----------------------------------------------------------------------------
// send table walking
//-----------------------------------------------------------------------------

// relative layout inside SendProp is stable even though the absolute offsets
// are not: m_pVarName, m_fHighLowMul, m_priority(+pad), m_Flags, m_ProxyFn,
// m_DataTableProxyFn, m_pDataTable, m_Offset
constexpr int FlagsFromName = 12;
constexpr int ProxyFromName = 20;
constexpr int TableFromName = 24;
constexpr int OffsetFromName = 28;
constexpr int PropTypeOffset = 8; // vtable, m_pMatchingRecvProp, m_Type

SendPropLayout s_propLayout;

const void *PropAt(const SendTable *table, int index)
{
    return static_cast<const uint8_t *>(table->m_pProps) + (size_t)index * s_propLayout.stride;
}

// Brute-forces the SendProp stride and m_pVarName offset against a real table.
// m_priority was added to SendProp mid-CS:GO and the struct is not versioned,
// so anything hardcoded here would be a silent corruption waiting to happen.
bool CalibrateSendPropLayout(const SendTable *table)
{
    if (!table || !IsReadable(table, sizeof(SendTable)) || table->m_nProps < 4)
    {
        return false;
    }

    for (int stride = 72; stride <= 112; stride += 4)
    {
        for (int nameOffset = 32; nameOffset + OffsetFromName + 4 <= stride; nameOffset += 4)
        {
            bool ok = true;
            int dataTableProps = 0;

            for (int i = 0; i < table->m_nProps && ok; i++)
            {
                const uint8_t *prop = static_cast<const uint8_t *>(table->m_pProps) + (size_t)i * stride;
                if (!IsReadable(prop, stride))
                {
                    ok = false;
                    break;
                }

                if (!IsPropName(ReadField<const char *>(prop, nameOffset)))
                {
                    ok = false;
                    break;
                }

                int type = ReadField<int>(prop, PropTypeOffset);
                if (type < 0 || type >= DPT_NUMSendPropTypes)
                {
                    ok = false;
                    break;
                }

                // a pointer misread as the offset field would blow past this
                int offset = ReadField<int>(prop, nameOffset + OffsetFromName) & SendPropOffsetMask;
                if (offset > 0x10000)
                {
                    ok = false;
                    break;
                }

                if (type == DPT_DataTable)
                {
                    const SendTable *child = ReadField<const SendTable *>(prop, nameOffset + TableFromName);
                    if (child)
                    {
                        if (!IsReadable(child, sizeof(SendTable)) || !IsPropName(child->m_pNetTableName))
                        {
                            ok = false;
                            break;
                        }

                        dataTableProps++;
                    }
                }
            }

            // require at least one resolvable child table so a degenerate
            // all-ints match cannot win over the real layout
            if (ok && dataTableProps > 0)
            {
                s_propLayout.stride = stride;
                s_propLayout.typeOffset = PropTypeOffset;
                s_propLayout.nameOffset = nameOffset;
                s_propLayout.flagsOffset = nameOffset + FlagsFromName;
                s_propLayout.proxyOffset = nameOffset + ProxyFromName;
                s_propLayout.tableOffset = nameOffset + TableFromName;
                s_propLayout.offsetOffset = nameOffset + OffsetFromName;
                s_propLayout.valid = true;
                return true;
            }
        }
    }

    return false;
}

const char *PropName(const void *prop)
{
    return ReadField<const char *>(prop, s_propLayout.nameOffset);
}

int PropType(const void *prop)
{
    return ReadField<int>(prop, s_propLayout.typeOffset);
}

int PropFlags(const void *prop)
{
    return ReadField<int>(prop, s_propLayout.flagsOffset);
}

int PropOffset(const void *prop)
{
    return ReadField<int>(prop, s_propLayout.offsetOffset) & SendPropOffsetMask;
}

const SendTable *PropDataTable(const void *prop)
{
    return ReadField<const SendTable *>(prop, s_propLayout.tableOffset);
}

SendTableProxyFn PropDataTableProxy(const void *prop)
{
    return ReadField<SendTableProxyFn>(prop, s_propLayout.proxyOffset);
}

//-----------------------------------------------------------------------------
// netvar table
//-----------------------------------------------------------------------------

struct Netvar
{
    int offset = -1;
    int elementCount = 0;
    int elementStride = 4;
};

// "CCSPlayer::m_iAccount" -> offset into the entity. For proxied tables such as
// the gamerules one the offset is into whatever object the proxy returns.
std::unordered_map<std::string, Netvar> s_netvars;
std::vector<std::string> s_classNames;

// className::propName -> the DPT_DataTable prop that redirects to another object
std::unordered_map<std::string, std::pair<const void *, SendTableProxyFn>> s_tableProxies;

bool ChildIsArray(const SendTable *child)
{
    return child->m_nProps > 0 && IsNumericName(PropName(PropAt(child, 0)));
}

// Goes through one network table and the ones inside it, and notes where each
// value sits.
void WalkSendTable(const std::string &className, const SendTable *table, int baseOffset, int depth)
{
    if (depth > 16 || !table || !IsReadable(table, sizeof(SendTable)))
    {
        return;
    }

    for (int i = 0; i < table->m_nProps; i++)
    {
        const void *prop = PropAt(table, i);
        if (!IsReadable(prop, s_propLayout.stride))
        {
            return;
        }

        const char *name = PropName(prop);
        if (!IsPropName(name))
        {
            return;
        }

        if (PropFlags(prop) & SPropExclude)
        {
            continue;
        }

        int offset = baseOffset + PropOffset(prop);

        if (PropType(prop) != DPT_DataTable)
        {
            Netvar var;
            var.offset = offset;

            // first definition wins: base class props arrive through
            // "baseclass" after the derived ones and must not clobber them
            s_netvars.emplace(className + "::" + name, var);

            continue;
        }

        const SendTable *child = PropDataTable(prop);
        if (!child || !IsReadable(child, sizeof(SendTable)))
        {
            continue;
        }

        if (!strcmp(name, "baseclass"))
        {
            WalkSendTable(className, child, offset, depth + 1);
            continue;
        }

        std::string key = className + "::" + name;

        if (SendTableProxyFn proxy = PropDataTableProxy(prop))
        {
            s_tableProxies.emplace(key, std::make_pair(prop, proxy));
        }

        if (child->m_nProps > 0 && !IsReadable(PropAt(child, 0), s_propLayout.stride * (child->m_nProps > 1 ? 2 : 1)))
        {
            continue;
        }

        if (ChildIsArray(child))
        {
            Netvar var;

            // SendPropArray3 leaves the parent datatable prop at offset 0 and
            // puts the real address on the numbered element props
            var.offset = offset + PropOffset(PropAt(child, 0));
            var.elementCount = child->m_nProps;
            var.elementStride = child->m_nProps > 1
                ? PropOffset(PropAt(child, 1)) - PropOffset(PropAt(child, 0))
                : 4;

            if (var.elementStride <= 0)
            {
                var.elementStride = 4;
            }

            s_netvars.emplace(key, var);

            continue;
        }

        Netvar var;
        var.offset = offset;
        s_netvars.emplace(key, var);

        // nested structs (m_AttributeManager -> m_Item -> ...) and proxied
        // tables both flatten into the parent's namespace
        WalkSendTable(className, child, offset, depth + 1);
    }
}

bool FindNetvar(const char *className, const char *propName, Netvar &out)
{
    auto it = s_netvars.find(std::string(className) + "::" + propName);
    if (it == s_netvars.end())
    {
        return false;
    }

    out = it->second;
    return true;
}

