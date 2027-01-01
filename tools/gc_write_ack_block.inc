void Inventory::WriteAckFile() const
{
    // 4.9: written through a temp file and renamed over, the same guarantee
    // inventory.txt already had. Truncating these in place was a real hazard:
    // a crash mid-write leaves a SHORT ack, and the launcher reads the ack to
    // decide "the game consumed this" vs "the game never saw it" — a short one
    // flips those decisions and resurrects consumed items (register C4's
    // class). A short seq file is worse still: it lets an item id be reused,
    // and the client caches item panels by id, so the new item inherits the old
    // one's picture.
    const std::string ackTempPath = std::string{ InventoryAckFilePath } + ".tmp";

    FILE *file = fopen(ackTempPath.c_str(), "w");
    if (!file)
    {
        Platform::Print("Inventory::WriteAckFile: FAILED to open %s\n", ackTempPath.c_str());
        return;
    }
    for (const uint64_t itemId : m_seenItemIds)
    {
        fprintf(file, "%u\n", HighItemId(itemId));
    }
    bool ok = (ferror(file) == 0);
    if (fclose(file) != 0)
    {
        ok = false;
    }
    if (!ok)
    {
        remove(ackTempPath.c_str());
        Platform::Print("Inventory::WriteAckFile: write to %s FAILED, previous ack left intact\n", InventoryAckFilePath);
        return;
    }
    if (!AtomicReplaceFile(ackTempPath.c_str(), InventoryAckFilePath))
    {
        Platform::Print("Inventory::WriteAckFile: replacing %s FAILED, launcher ack data may be stale\n", InventoryAckFilePath);
        return;
    }

    // Advance the never-reuse-an-id high-water mark (see InventorySeqFilePath).
    // WriteAckFile runs after every boot read, every mutation's file write and
    // every mid-session adoption, so the mark can never lag an allocation for
    // longer than the current operation.
    if (m_lastHighItemId > m_persistedHighItemId)
    {
        const std::string seqTempPath = std::string{ InventorySeqFilePath } + ".tmp";
        if (FILE *seqFile = fopen(seqTempPath.c_str(), "w"))
        {
            fprintf(seqFile, "%u\n", m_lastHighItemId);
            bool seqOk = (ferror(seqFile) == 0);
            if (fclose(seqFile) != 0)
            {
                seqOk = false;
            }
            if (!seqOk)
            {
                remove(seqTempPath.c_str());
                Platform::Print("Inventory::WriteAckFile: write to %s FAILED, previous mark left intact\n", InventorySeqFilePath);
            }
            else if (AtomicReplaceFile(seqTempPath.c_str(), InventorySeqFilePath))
            {
                m_persistedHighItemId = m_lastHighItemId;
            }
        }
    }
}
