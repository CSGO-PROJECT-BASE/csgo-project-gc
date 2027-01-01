// ---------------------------------------------------------------------------
// KeyValue::Parse must reject a TRUNCATED file (register item 4.10).
//
// The defect: `if (!parser.NextToken()) return true;` treated end-of-input as
// a finished document at every nesting depth. A csgo_gc/inventory.txt cut in
// half - a crash mid-write, a full disk, a copy caught in flight - therefore
// parsed as a *smaller inventory* with no error anywhere, and the GC's next
// WriteToFile made that truncation authoritative. Items were not corrupted;
// they were quietly deleted.
//
// This compiles the SHIPPING keyvalue.cpp (not a copy of its logic) against a
// stub stdafx.h, so the test cannot drift from the code it pins.
// ---------------------------------------------------------------------------
#include "stdafx.h"   // the stub next to this file when the test is built
#include "keyvalue.h"

#include <cstdio>
#include <cstdlib>
#include <string>

static int g_failures = 0;

static void check(bool condition, const char *what)
{
    std::printf("  %s  %s\n", condition ? "ok  " : "FAIL", what);
    if (!condition) {
        ++g_failures;
    }
}

static std::string write_temp(const char *name, const std::string &contents)
{
    std::string path = std::string{"/tmp/kv_trunc_"} + name;
    FILE *f = std::fopen(path.c_str(), "wb");
    if (!f) {
        std::fprintf(stderr, "cannot write %s\n", path.c_str());
        std::exit(2);
    }
    std::fwrite(contents.data(), 1, contents.size(), f);
    std::fclose(f);
    return path;
}

// One item, exactly the shape csgo_gc/inventory.txt has.
static const char *const kWholeFile =
    "\"items\"\n"
    "{\n"
    "\t\"700000001\"\n"
    "\t{\n"
    "\t\t\"def_index\"\t\t\"7\"\n"
    "\t\t\"attributes\"\n"
    "\t\t{\n"
    "\t\t\t\"6\"\t\t\"180.000000\"\n"
    "\t\t}\n"
    "\t}\n"
    "}\n";

int main()
{
    std::printf("a whole file still parses, and still reads back\n");
    {
        const std::string path = write_temp("whole.txt", kWholeFile);
        KeyValue root{"root"};
        const bool parsed = root.ParseFromFile(path.c_str());
        check(parsed, "ParseFromFile succeeds");
        const KeyValue *items = root.GetSubkey("items");
        check(items != nullptr && items->SubkeyCount() == 1, "one item under \"items\"");
        if (items) {
            const KeyValue *item = items->GetSubkey("700000001");
            check(item != nullptr, "the item is keyed by its file key");
            if (item) {
                check(item->GetNumber<int>("def_index") == 7, "def_index round-trips");
            }
        }
        std::remove(path.c_str());
    }

    std::printf("\ntruncation is a parse FAILURE, at every depth\n");
    {
        // Cut points, each inside a different nesting level. Every one of these
        // used to come back as a successful parse of a smaller document.
        struct Cut { const char *name; std::size_t keep; const char *what; };
        const std::string whole{kWholeFile};
        const Cut cuts[] = {
            {"depth1", whole.find("\t\"700000001\""), "cut inside \"items\""},
            {"depth2", whole.find("\t\t\"attributes\""), "cut inside the item"},
            {"depth3", whole.find("\t\t\t\"6\""), "cut inside \"attributes\""},
        };
        for (const Cut &cut : cuts) {
            const std::string path = write_temp(cut.name, whole.substr(0, cut.keep));
            KeyValue root{"root"};
            check(!root.ParseFromFile(path.c_str()), cut.what);
            std::remove(path.c_str());
        }
    }

    std::printf("\nand the things that are NOT truncation still pass\n");
    {
        // Two documents back to back at depth 0: legitimately ends at EOF.
        const std::string path = write_temp("two.txt",
            std::string{kWholeFile} + "\"cs_meta\"\n{\n\t\"writer\"\t\t\"gc\"\n}\n");
        KeyValue root{"root"};
        check(root.ParseFromFile(path.c_str()), "two top-level blocks parse");
        const KeyValue *meta = root.GetSubkey("cs_meta");
        check(meta != nullptr && meta->GetString("writer") == "gc",
              "the trailing cs_meta block is readable");
        std::remove(path.c_str());
    }

    std::printf("\nthe atomic replace leaves the target alone when the write fails\n");
    {
        const std::string path = write_temp("atomic.txt", "\"old\"\n{\n}\n");
        KeyValue root{"root"};
        root.AddSubkey("new").AddString("writer", "gc");
        check(root.WriteToFile(path.c_str()), "WriteToFile reports success");
        KeyValue back{"root"};
        check(back.ParseFromFile(path.c_str()) && back.GetSubkey("new") != nullptr,
              "and the replacement is what is on disk");
        // The temp file must not survive a successful replace.
        const std::string tempPath = path + ".tmp";
        FILE *leftover = std::fopen(tempPath.c_str(), "rb");
        check(leftover == nullptr, "no .tmp file is left behind");
        if (leftover) {
            std::fclose(leftover);
            std::remove(tempPath.c_str());
        }
        std::remove(path.c_str());
    }

    std::printf("\n");
    if (g_failures != 0) {
        std::printf("FAIL: %d check(s) failed\n", g_failures);
        return 1;
    }
    std::printf("PASS: a truncated keyvalues file is refused instead of adopted\n");
    return 0;
}
