// ---------------------------------------------------------------------------
// Runs the SO-wave batching that the case-opening flicker fix rests on.
//
// What is being pinned, after the protocol turned out to be narrower than the
// work order assumed: an operation's MODIFICATIONS become one message, and
// creates and destroys stay individual messages because CMsgSOMultipleObjects
// has nowhere to put them (objects_modified is its only repeated field -- see
// protobufs/gcsdk_gcmessages.proto, mirrored exactly by the stub next door).
//
// SOWave and BuildUpdateBatch are extracted VERBATIM by
// run_wave_batch_tests.sh, so this cannot drift from what ships.
// ---------------------------------------------------------------------------
#include "so_wave_stub_protobuf.h"

#include <cstdio>
#include <string>
#include <vector>

int g_failures = 0;

void check(bool condition, const char *what)
{
    if (condition) {
        std::printf("  ok    %s\n", what);
    } else {
        std::printf("  FAIL  %s\n", what);
        g_failures++;
    }
}

// The real SOWave, out of gc_client.h.
#include "so_wave_class.inc"

// The real batch builder, out of gc_client_waves.cpp.
#include "so_wave_batch.inc"

CMsgSOSingleObject MakeSingle(int typeId, const char *data, uint64_t version, uint64_t owner)
{
    CMsgSOSingleObject single;
    single.set_type_id(typeId);
    single.set_object_data(data);
    single.set_version(version);
    single.mutable_owner_soid()->set_type(1);
    single.mutable_owner_soid()->set_id(owner);
    return single;
}

// What SendWave does with a wave, in the order it does it. Kept here rather
// than extracted because the real one posts through ClientGC; the ORDER is the
// part worth pinning and it is trivially readable in both.
std::vector<std::string> EmissionOrder(const SOWave &wave, bool batchUpdates)
{
    std::vector<std::string> messages;
    for (const SOWave::Entry &entry : wave.Entries()) {
        if (entry.kind == SOWave::Kind::Removed) {
            messages.push_back("destroy:" + entry.single.object_data());
        }
    }
    if (batchUpdates) {
        CMsgSOMultipleObjects batch;
        BuildUpdateBatch(wave, batch);
        if (batch.objects_modified_size()) {
            messages.push_back("multi:" + std::to_string(batch.objects_modified_size()));
        }
    } else {
        for (const SOWave::Entry &entry : wave.Entries()) {
            if (entry.kind == SOWave::Kind::Modified) {
                messages.push_back("update:" + entry.single.object_data());
            }
        }
    }
    for (const SOWave::Entry &entry : wave.Entries()) {
        if (entry.kind == SOWave::Kind::Added) {
            messages.push_back("create:" + entry.single.object_data());
        }
    }
    return messages;
}

int main()
{
    constexpr uint64_t kVersion = 7;
    constexpr uint64_t kOwner = 76561198000000000ull;

    std::printf("== an unbox: three messages, and the removals go first ==\n");
    {
        SOWave unbox;
        unbox.Remove(MakeSingle(1, "crate", kVersion, kOwner));
        unbox.Remove(MakeSingle(1, "key", kVersion, kOwner));
        unbox.Create(MakeSingle(1, "unboxed", kVersion, kOwner));

        const std::vector<std::string> order = EmissionOrder(unbox, /*batchUpdates=*/true);
        check(order.size() == 3, "three messages - the protocol cannot make this fewer");
        check(order[0] == "destroy:crate" && order[1] == "destroy:key",
              "the case and the key are destroyed first");
        check(order[2] == "create:unboxed", "and only then is the result created");
    }

    std::printf("\n== a storage-unit extract: two updates become one message ==\n");
    {
        SOWave extract;
        extract.Update(MakeSingle(1, "item", kVersion, kOwner));
        extract.Update(MakeSingle(1, "casket", kVersion, kOwner));

        CMsgSOMultipleObjects batch;
        BuildUpdateBatch(extract, batch);
        check(batch.objects_modified_size() == 2, "both modifications are in one message");
        check(batch.has_version() && batch.version() == kVersion, "the cache version came across");
        check(batch.owner_soid().id() == kOwner, "so did the owner");

        check(EmissionOrder(extract, /*batchUpdates=*/true).size() == 1,
              "so the client sees one message");
        check(EmissionOrder(extract, /*batchUpdates=*/false).size() == 2,
              "and so_wave_batch 0 still sends two");
    }

    std::printf("\n== a re-key: the old identity dies before the new one appears ==\n");
    {
        SOWave rekey;
        rekey.Remove(MakeSingle(1, "old-id", kVersion, kOwner));
        rekey.Create(MakeSingle(1, "new-id", kVersion, kOwner));

        const std::vector<std::string> order = EmissionOrder(rekey, /*batchUpdates=*/true);
        check(order.size() == 2 && order[0] == "destroy:old-id" && order[1] == "create:new-id",
              "destroy, then create - never the cache holding both");
    }

    std::printf("\n== a sticker apply: a removal and a modification ==\n");
    {
        SOWave sticker;
        sticker.Remove(MakeSingle(1, "sticker", kVersion, kOwner));
        sticker.Update(MakeSingle(1, "weapon", kVersion, kOwner));

        const std::vector<std::string> order = EmissionOrder(sticker, /*batchUpdates=*/true);
        check(order.size() == 2 && order[0] == "destroy:sticker" && order[1] == "multi:1",
              "the consumed sticker leaves before the weapon changes");
    }

    std::printf("\n== creates and destroys never enter a batch ==\n");
    {
        SOWave mixed;
        mixed.Remove(MakeSingle(1, "gone", kVersion, kOwner));
        mixed.Update(MakeSingle(1, "changed", kVersion, kOwner));
        mixed.Create(MakeSingle(1, "new", kVersion, kOwner));

        CMsgSOMultipleObjects batch;
        BuildUpdateBatch(mixed, batch);
        check(batch.objects_modified_size() == 1,
              "only the modification is in the batch");
        check(batch.objects_modified().front().object_data() == "changed",
              "and it is the right one");
    }

    std::printf("\n== empty pieces are skipped, so handlers need no if at every site ==\n");
    {
        SOWave partial;
        partial.Remove(CMsgSOSingleObject{});                     // a scrape that removed nothing
        partial.Update(MakeSingle(1, "weapon", kVersion, kOwner));
        check(partial.Entries().size() == 1, "the empty message never entered the wave");
        check(EmissionOrder(partial, /*batchUpdates=*/true).size() == 1,
              "and produced no phantom destroy");
    }

    std::printf("\n== an already-built CMsgSOMultipleObjects folds in ==\n");
    {
        CMsgSOMultipleObjects acknowledged;
        acknowledged.set_version(kVersion);
        acknowledged.mutable_owner_soid()->set_id(kOwner);
        acknowledged.add_objects_modified()->set_object_data("acked");

        SOWave use;
        use.Remove(MakeSingle(1, "gift", kVersion, kOwner));
        use.UpdateMultiple(acknowledged);
        use.Update(MakeSingle(1, "wallet", kVersion, kOwner));

        CMsgSOMultipleObjects batch;
        BuildUpdateBatch(use, batch);
        check(batch.objects_modified_size() == 2,
              "the acknowledgement and the update share one message");
        check(batch.objects_modified().front().object_data() == "acked",
              "carrying their payloads intact");
    }

    if (g_failures) {
        std::printf("\nFAIL: %d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("\nPASS: modifications batch, creates and destroys do not, removals go first\n");
    return 0;
}
