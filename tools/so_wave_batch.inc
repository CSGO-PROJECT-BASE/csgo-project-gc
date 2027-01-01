// Folds one modification into the batch.
//
// objects_modified is the ONLY repeated field CMsgSOMultipleObjects has in this
// protocol (protobufs/gcsdk_gcmessages.proto) -- there is no objects_added and
// no objects_removed -- so this is the only kind of delta that can ever share a
// message with another one.
void AppendToBatch(CMsgSOMultipleObjects &batch, const CMsgSOSingleObject &single)
{
    if (!batch.has_version())
    {
        batch.set_version(single.version());
        *batch.mutable_owner_soid() = single.owner_soid();
    }

    CMsgSOMultipleObjects_SingleObject *object = batch.add_objects_modified();
    object->set_type_id(single.type_id());
    object->set_object_data(single.object_data());
}

// Folds an already-built CMsgSOMultipleObjects (the acknowledge and equip paths
// build their own) into the batch.
void AppendToBatch(CMsgSOMultipleObjects &batch, const CMsgSOMultipleObjects &source)
{
    if (!batch.has_version())
    {
        batch.set_version(source.version());
        *batch.mutable_owner_soid() = source.owner_soid();
    }

    for (const CMsgSOMultipleObjects_SingleObject &object : source.objects_modified())
    {
        *batch.add_objects_modified() = object;
    }
}

// Collects every modification in the wave into one message.
//
// Free function on purpose: it is the whole of the batching decision, it
// touches no ClientGC state, and tools/run_wave_batch_tests.sh extracts it
// verbatim and runs it.
void BuildUpdateBatch(const SOWave &wave, CMsgSOMultipleObjects &batch)
{
    for (const SOWave::Entry &entry : wave.Entries())
    {
        switch (entry.kind)
        {
        case SOWave::Kind::Modified:
            AppendToBatch(batch, entry.single);
            break;
        case SOWave::Kind::ModifiedMultiple:
            AppendToBatch(batch, entry.multiple);
            break;
        default:
            break; // removals and additions cannot share a message
        }
    }
}
