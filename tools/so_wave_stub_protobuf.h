#pragma once
// ---------------------------------------------------------------------------
// Stand-ins for the four generated protobuf types the SO-wave batching touches.
//
// Inventory and ClientGC are built on seven generated protobuf headers that
// cannot exist outside the real build, which is why the rest of this repo's GC
// tests are source audits. The BATCHING, though, is pure data movement over a
// handful of accessors -- so those accessors are declared here, the real code
// is extracted verbatim on top of them, and the guarantee is actually RUN.
//
// This is a TEST fixture. It deliberately implements only what the extracted
// code calls: if that code starts needing something else, this fails to compile
// rather than quietly testing a different function.
// ---------------------------------------------------------------------------
#include <cstdint>
#include <string>
#include <vector>

class CMsgSOIDOwner
{
public:
    void set_type(int type) { m_type = type; }
    void set_id(uint64_t id) { m_id = id; }
    int type() const { return m_type; }
    uint64_t id() const { return m_id; }

private:
    int m_type{};
    uint64_t m_id{};
};

class CMsgSOMultipleObjects_SingleObject
{
public:
    void set_type_id(int typeId) { m_typeId = typeId; }
    void set_object_data(const std::string &data) { m_objectData = data; }
    int type_id() const { return m_typeId; }
    const std::string &object_data() const { return m_objectData; }

private:
    int m_typeId{};
    std::string m_objectData;
};

class CMsgSOSingleObject
{
public:
    void set_type_id(int typeId) { m_typeId = typeId; m_hasTypeId = true; }
    void set_object_data(const std::string &data) { m_objectData = data; m_hasObjectData = true; }
    void set_version(uint64_t version) { m_version = version; }
    CMsgSOIDOwner *mutable_owner_soid() { return &m_owner; }

    bool has_type_id() const { return m_hasTypeId; }
    bool has_object_data() const { return m_hasObjectData; }
    int type_id() const { return m_typeId; }
    const std::string &object_data() const { return m_objectData; }
    uint64_t version() const { return m_version; }
    const CMsgSOIDOwner &owner_soid() const { return m_owner; }

private:
    bool m_hasTypeId{};
    bool m_hasObjectData{};
    int m_typeId{};
    std::string m_objectData;
    uint64_t m_version{};
    CMsgSOIDOwner m_owner;
};

class CMsgSOMultipleObjects
{
public:
    using SingleObject = CMsgSOMultipleObjects_SingleObject;

    bool has_version() const { return m_hasVersion; }
    void set_version(uint64_t version) { m_version = version; m_hasVersion = true; }
    uint64_t version() const { return m_version; }

    CMsgSOIDOwner *mutable_owner_soid() { return &m_owner; }
    const CMsgSOIDOwner &owner_soid() const { return m_owner; }

    // objects_modified and NOTHING ELSE.
    //
    // This mirrors protobufs/gcsdk_gcmessages.proto exactly, on purpose. The
    // first version of the batching assumed objects_added and objects_removed
    // existed; they do not, in this message or in any other in that directory,
    // and the real build is where that was found out. Leaving them out of the
    // stub means the same mistake fails HERE next time, in a test that runs in
    // a second, rather than in a twenty-minute MSVC build.
    SingleObject *add_objects_modified() { return &m_modified.emplace_back(); }
    int objects_modified_size() const { return static_cast<int>(m_modified.size()); }
    const std::vector<SingleObject> &objects_modified() const { return m_modified; }

private:
    bool m_hasVersion{};
    uint64_t m_version{};
    CMsgSOIDOwner m_owner;
    std::vector<SingleObject> m_modified;
};
