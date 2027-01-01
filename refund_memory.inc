// Part of refund.cpp: Reading memory safely
// Not built on its own: refund.cpp includes the parts in order, as one file, so
// they share their variables. Add no #include of it anywhere else.
// ---- part starts ----
//-----------------------------------------------------------------------------
// memory helpers
//-----------------------------------------------------------------------------

#if !defined(_WIN32)
// The process's readable ranges, from /proc/self/maps. This is what PatchVTable
// uses to learn a page's protection so it can be put back exactly; it is NOT
// what decides whether an address may be read (see SafeRead below), because
// the file is a snapshot -- a region freed between the read and the use is
// still listed -- and a stale "readable" is a segfault a few frames later.
struct ReadableRange
{
    uintptr_t start;
    uintptr_t end;
    int prot; // PROT_* bits, so a patched page can be put back exactly
};

std::vector<ReadableRange> s_readableRanges;

// Reads the list of memory that can be read (Linux).
void RefreshReadableRanges()
{
    s_readableRanges.clear();
    FILE *maps = fopen("/proc/self/maps", "r");
    if (!maps)
    {
        return;
    }
    char line[512];
    while (fgets(line, sizeof(line), maps))
    {
        // a path longer than the buffer splits the line; the tail chunks
        // would otherwise be parsed as if they were fresh entries
        size_t length = strlen(line);
        bool complete = length > 0 && line[length - 1] == '\n';
        if (!complete)
        {
            int c;
            while ((c = fgetc(maps)) != EOF && c != '\n')
            {
            }
        }

        unsigned long start = 0, end = 0;
        char perms[8] = {};
        if (sscanf(line, "%lx-%lx %7s", &start, &end, perms) == 3 && perms[0] == 'r')
        {
            int prot = PROT_READ;
            if (perms[1] == 'w')
            {
                prot |= PROT_WRITE;
            }
            if (perms[2] == 'x')
            {
                prot |= PROT_EXEC;
            }
            s_readableRanges.push_back({ start, end, prot });
        }
    }
    fclose(maps);
}

bool InReadableRange(uintptr_t begin, uintptr_t end, int *protOut = nullptr)
{
    for (const ReadableRange &range : s_readableRanges)
    {
        if (begin >= range.start && end <= range.end)
        {
            if (protOut)
            {
                *protOut = range.prot;
            }
            return true;
        }
    }
    return false;
}

// Copies [address, address + size) into out through the kernel, which answers
// EFAULT for anything unmapped instead of raising SIGSEGV in this process.
// process_vm_readv on one's own pid needs no ptrace permission (the same
// thread group is always allowed), so this works under Yama too. If the call
// is unavailable (seccomp, an ancient kernel) the maps snapshot is the fallback.
bool SafeRead(void *out, const void *address, size_t size)
{
    static bool s_probeUnavailable;
    if (!s_probeUnavailable)
    {
        iovec local{ out, size };
        iovec remote{ const_cast<void *>(address), size };
        ssize_t got = process_vm_readv(getpid(), &local, 1, &remote, 1, 0);
        if (got == static_cast<ssize_t>(size))
        {
            return true;
        }
        if (got >= 0 || errno == EFAULT)
        {
            return false; // partially or wholly unmapped
        }
        // ENOSYS / EPERM / EINVAL: the probe itself does not work here
        s_probeUnavailable = true;
        Platform::Print("refund: process_vm_readv unavailable (errno %d), falling back to /proc/self/maps\n", errno);
    }

    const uintptr_t begin = reinterpret_cast<uintptr_t>(address);
    if (!InReadableRange(begin, begin + size))
    {
        RefreshReadableRanges();
        if (!InReadableRange(begin, begin + size))
        {
            return false;
        }
    }
    memcpy(out, address, size);
    return true;
}
#endif

// True when that piece of memory can be read without crashing.
bool IsReadable(const void *address, size_t size)
{
    if (!address)
    {
        return false;
    }

#if !defined(_WIN32)
    // every size asked about here is a struct or a slot; probe in chunks so a
    // larger request never needs more scratch than this
    uint8_t scratch[256];
    const uint8_t *cursor = static_cast<const uint8_t *>(address);
    while (size > 0)
    {
        size_t chunk = size < sizeof(scratch) ? size : sizeof(scratch);
        if (!SafeRead(scratch, cursor, chunk))
        {
            return false;
        }
        cursor += chunk;
        size -= chunk;
    }
    return true;
#else
    MEMORY_BASIC_INFORMATION info;
    if (!VirtualQuery(address, &info, sizeof(info)))
    {
        return false;
    }

    if (info.State != MEM_COMMIT)
    {
        return false;
    }

    constexpr DWORD readable = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY
        | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;

    if (!(info.Protect & readable) || (info.Protect & PAGE_GUARD))
    {
        return false;
    }

    const uint8_t *regionEnd = static_cast<const uint8_t *>(info.BaseAddress) + info.RegionSize;
    return static_cast<const uint8_t *>(address) + size <= regionEnd;
#endif
}

// a send prop name is a short printable identifier; used to validate that a
// candidate SendProp stride/field offset actually lands on m_pVarName
bool IsPropName(const char *name)
{
    if (!name)
    {
        return false;
    }

    // Pull the candidate string in through the readability probe rather than
    // dereferencing it: a wrong stride/offset guess reads a pointer-sized
    // garbage value here, and the guess is rejected by the answer, not by a
    // fault. Read up to the page boundary first so a name that sits at the
    // very end of a mapped page is still accepted.
    char text[64];
    const uintptr_t start = reinterpret_cast<uintptr_t>(name);
    constexpr uintptr_t PageMask = 4095;
    size_t toPageEnd = static_cast<size_t>((start | PageMask) + 1 - start);
    size_t first = toPageEnd < sizeof(text) ? toPageEnd : sizeof(text);
    if (!IsReadable(name, first))
    {
        return false;
    }
    memcpy(text, name, first);

    size_t have = first;
    if (memchr(text, '\0', have) == nullptr && have < sizeof(text))
    {
        size_t rest = sizeof(text) - have;
        if (!IsReadable(name + have, rest))
        {
            return false;
        }
        memcpy(text + have, name + have, rest);
        have = sizeof(text);
    }

    for (size_t i = 0; i < have; i++)
    {
        char c = text[i];
        if (c == '\0')
        {
            return i > 0;
        }

        if (c < 0x20 || c > 0x7e)
        {
            return false;
        }
    }

    return false;
}

bool IsNumericName(const char *name)
{
    if (!name || !*name)
    {
        return false;
    }

    for (const char *c = name; *c; c++)
    {
        if (*c < '0' || *c > '9')
        {
            return false;
        }
    }

    return true;
}

template<typename T>
T ReadField(const void *base, int offset)
{
    T value;
    memcpy(&value, static_cast<const uint8_t *>(base) + offset, sizeof(T));
    return value;
}

template<typename T>
void WriteField(void *base, int offset, const T &value)
{
    memcpy(static_cast<uint8_t *>(base) + offset, &value, sizeof(T));
}

