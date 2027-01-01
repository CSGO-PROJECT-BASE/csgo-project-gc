// ---------------------------------------------------------------------------
// inventory_ack.txt and inventory_seq.txt must be replaced, never truncated in
// place (register item 4.9).
//
// Why it matters: the launcher reads the ack to decide, for every item it holds
// that a game-authored file no longer lists, whether the game CONSUMED it
// (trade-up ingredient, opened case) or never saw it at all. A short ack flips
// those decisions - consumed items come back, and register item C4 is the class
// of bug that produces. A short seq file is worse: it lets an item id be reused,
// and the client caches item panels by id, so the next item to take that id
// inherits the old one's picture.
//
// Inventory::WriteAckFile and HighItemId are extracted VERBATIM by
// run_ack_atomicity_tests.sh and run inside the shell below, so this exercises
// the shipping code. AtomicReplaceFile is the real one, compiled out of
// keyvalue.cpp.
// ---------------------------------------------------------------------------
#include "stdafx.h"
#include "keyvalue.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <unordered_set>
#include <sys/stat.h>
#include <unistd.h>

// The two sidecar paths. `constexpr const char *` in the shipping file; plain
// pointers here so each check can aim them somewhere disposable.
static std::string g_ackPath;
static std::string g_seqPath;
static const char *InventoryAckFilePath = nullptr;
static const char *InventorySeqFilePath = nullptr;

// Extracted verbatim: the file-key derivation the ack is written in terms of.
#include "gc_high_item_id.inc"

// Just enough Inventory for WriteAckFile: the three members it reads and the
// one it writes. Every one of them is declared here with the type the shipping
// header gives it.
class Inventory {
public:
    std::unordered_set<uint64_t> m_seenItemIds;
    uint32_t m_lastHighItemId{};
    mutable uint32_t m_persistedHighItemId{};

    void WriteAckFile() const;
};

// Extracted verbatim: the function under test.
#include "gc_write_ack_block.inc"

static int g_failures = 0;

static void check(bool condition, const char *what)
{
    std::printf("  %s  %s\n", condition ? "ok  " : "FAIL", what);
    if (!condition) {
        ++g_failures;
    }
}

static std::string read_file(const std::string &path)
{
    FILE *f = std::fopen(path.c_str(), "rb");
    if (!f) {
        return {};
    }
    std::string out;
    char buffer[512];
    size_t got;
    while ((got = std::fread(buffer, 1, sizeof(buffer), f)) > 0) {
        out.append(buffer, got);
    }
    std::fclose(f);
    return out;
}

static void write_file(const std::string &path, const std::string &contents)
{
    FILE *f = std::fopen(path.c_str(), "wb");
    if (!f) {
        std::fprintf(stderr, "cannot write %s\n", path.c_str());
        std::exit(2);
    }
    std::fwrite(contents.data(), 1, contents.size(), f);
    std::fclose(f);
}

static bool exists(const std::string &path)
{
    struct stat st;
    return stat(path.c_str(), &st) == 0;
}

int main()
{
    char dirTemplate[] = "/tmp/cs_ack_XXXXXX";
    const char *dir = mkdtemp(dirTemplate);
    if (!dir) {
        std::fprintf(stderr, "mkdtemp failed\n");
        return 2;
    }
    g_ackPath = std::string{dir} + "/inventory_ack.txt";
    g_seqPath = std::string{dir} + "/inventory_seq.txt";
    InventoryAckFilePath = g_ackPath.c_str();
    InventorySeqFilePath = g_seqPath.c_str();

    std::printf("a normal write lands, completely, and cleans up after itself\n");
    {
        Inventory inventory;
        // Item ids are composed (low | high << 32); the ack lists the HIGH
        // half, which is the key the launcher matches on.
        inventory.m_seenItemIds = {700000001ULL << 32, 700000002ULL << 32};
        inventory.m_lastHighItemId = 700000002;
        inventory.WriteAckFile();

        const std::string ack = read_file(g_ackPath);
        check(ack.find("700000001") != std::string::npos &&
              ack.find("700000002") != std::string::npos,
              "both seen ids are in the ack");
        check(!exists(g_ackPath + ".tmp"), "no ack .tmp is left behind");
        check(read_file(g_seqPath) == "700000002\n", "the seq high-water mark was written");
        check(!exists(g_seqPath + ".tmp"), "no seq .tmp is left behind");
        check(inventory.m_persistedHighItemId == 700000002,
              "and the in-memory mark only advanced once the file did");
    }

    std::printf("\na write that cannot start leaves the PREVIOUS ack intact\n");
    {
        // The discriminator between "replace" and "truncate in place". Blocking
        // the temp path stops a replacing writer before it has touched the real
        // file; a writer that opens the real file directly has already
        // destroyed it by the time it fails. Nothing else can tell the two
        // apart from the outside.
        const std::string previous = "700000001\n700000002\n";
        write_file(g_ackPath, previous);
        if (mkdir((g_ackPath + ".tmp").c_str(), 0755) != 0) {
            std::fprintf(stderr, "could not block the temp path\n");
            return 2;
        }

        Inventory inventory;
        inventory.m_seenItemIds = {900000009ULL << 32};
        inventory.m_lastHighItemId = 900000009;
        inventory.WriteAckFile();

        check(read_file(g_ackPath) == previous,
              "the old ack is byte-for-byte what it was");
        check(inventory.m_persistedHighItemId == 0,
              "and nothing claims the new mark was persisted");
        rmdir((g_ackPath + ".tmp").c_str());
    }

    std::printf("\nthe seq mark does not advance when its own write cannot start\n");
    {
        std::remove(g_seqPath.c_str());
        if (mkdir((g_seqPath + ".tmp").c_str(), 0755) != 0) {
            std::fprintf(stderr, "could not block the seq temp path\n");
            return 2;
        }
        Inventory inventory;
        inventory.m_seenItemIds = {700000005ULL << 32};
        inventory.m_lastHighItemId = 700000005;
        inventory.WriteAckFile();
        check(inventory.m_persistedHighItemId == 0,
              "an unwritten seq file never advances the mark (ids stay unique)");
        rmdir((g_seqPath + ".tmp").c_str());
    }

    std::remove(g_ackPath.c_str());
    std::remove(g_seqPath.c_str());
    rmdir(dir);

    std::printf("\n");
    if (g_failures != 0) {
        std::printf("FAIL: %d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("PASS: the ack and seq sidecars are replaced, never truncated in place\n");
    return 0;
}
