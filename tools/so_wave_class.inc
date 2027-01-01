class SOWave
{
public:
    enum class Kind
    {
        Removed,          // k_ESOMsg_Destroy -- always its own message
        Added,            // k_ESOMsg_Create  -- always its own message
        Modified,         // k_ESOMsg_Update  -> folds into objects_modified
        ModifiedMultiple, // an already-built CMsgSOMultipleObjects
    };

    struct Entry
    {
        Kind kind;
        CMsgSOSingleObject single;
        CMsgSOMultipleObjects multiple;
    };

    // Each of these is a no-op when the message is empty, so callers can hand
    // over optional pieces (a scrape that removed nothing, a casket update that
    // did not happen) without an `if` at every site.
    void Remove(const CMsgSOSingleObject &single) { Push(Kind::Removed, single); }
    void Create(const CMsgSOSingleObject &single) { Push(Kind::Added, single); }
    void Update(const CMsgSOSingleObject &single) { Push(Kind::Modified, single); }

    void UpdateMultiple(const CMsgSOMultipleObjects &multiple)
    {
        if (!multiple.objects_modified_size())
        {
            return;
        }

        Entry &entry = m_entries.emplace_back();
        entry.kind = Kind::ModifiedMultiple;
        entry.multiple = multiple;
    }

    bool Empty() const { return m_entries.empty(); }
    const std::vector<Entry> &Entries() const { return m_entries; }

private:
    void Push(Kind kind, const CMsgSOSingleObject &single)
    {
        if (!single.has_type_id() || !single.has_object_data())
        {
            return;
        }

        Entry &entry = m_entries.emplace_back();
        entry.kind = kind;
        entry.single = single;
    }

    std::vector<Entry> m_entries;
};
