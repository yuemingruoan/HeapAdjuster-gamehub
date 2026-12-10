/*
 * GameHub Native GTA V Heap Adjuster (HeapAdjuster.ghmod.dll)
 *
 * Pure Win32 C++17 plugin implementing the GameHub Standard Native Mod ABI v1
 * (`gh_mod_init` / `gh_mod_shutdown`) with zero ScriptHookV or external CRT DLL
 * dependencies.
 *
 * Inspired by CitizenFX Collective's `gtav-heap-adjuster` and Dilapidated's
 * `gtav-HeapAdjuster-ini`. Licensed under Apache-2.0 (see LICENSE).
 */

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "gh_mod_api.h"

namespace {

constexpr const char* kLogTag = "HeapAdjuster";
constexpr uint32_t kDefaultHeapSizeMb = 750u;
constexpr uint32_t kMinHeapSizeMb = 256u;
constexpr uint32_t kMaxHeapSizeMb = 2047u; // Keeps heapBytes <= INT32_MAX
constexpr uint32_t kBytesPerMiB = 1024u * 1024u;
constexpr uint32_t kMinPlausibleOldBytes = 128u * kBytesPerMiB;
constexpr uint32_t kMaxPlausibleOldBytes = 3072u * kBytesPerMiB;

const GhHostApi* g_host = nullptr;
bool g_initialized = false;

void LogMsg(GhLogLevel level, const char* msg) {
    if (g_host && g_host->log && msg) {
        g_host->log(static_cast<int32_t>(level), kLogTag, msg);
    }
}

void LogFmt(GhLogLevel level, const char* fmt, ...) {
    if (!g_host || !g_host->log || !fmt) {
        return;
    }
    char buf[512];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    g_host->log(static_cast<int32_t>(level), kLogTag, buf);
}

// ============================================================================
// Minimal UTF-8 / Win32 file & JSON helpers (zero stdlib DLL / heap bloat)
// ============================================================================

bool ReadFileToBuffer(const char* utf8Path, char* outBuf, size_t maxBytes, size_t* outLen) {
    if (!utf8Path || !*utf8Path || !outBuf || maxBytes < 2) {
        return false;
    }

    wchar_t wpath[MAX_PATH * 2];
    int wlen = MultiByteToWideChar(CP_UTF8, 0, utf8Path, -1, wpath, static_cast<int>(sizeof(wpath) / sizeof(wpath[0])));
    if (wlen <= 1) {
        return false;
    }

    HANDLE hFile = CreateFileW(
        wpath,
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr
    );
    if (hFile == INVALID_HANDLE_VALUE) {
        return false;
    }

    LARGE_INTEGER fileSize{};
    if (!GetFileSizeEx(hFile, &fileSize) || fileSize.QuadPart <= 0 ||
        static_cast<uint64_t>(fileSize.QuadPart) >= maxBytes) {
        CloseHandle(hFile);
        return false;
    }

    DWORD toRead = static_cast<DWORD>(fileSize.QuadPart);
    DWORD bytesRead = 0;
    BOOL ok = ReadFile(hFile, outBuf, toRead, &bytesRead, nullptr);
    CloseHandle(hFile);
    if (!ok || bytesRead == 0) {
        return false;
    }

    outBuf[bytesRead] = '\0';
    if (outLen) {
        *outLen = static_cast<size_t>(bytesRead);
    }
    return true;
}

const char* SkipWs(const char* p, const char* end) {
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) {
        ++p;
    }
    return p;
}

// Parses a JSON string starting at opening '"'. Writes unescaped ASCII into outBuf.
// Returns pointer one past closing '"', or nullptr on error.
const char* ParseJsonString(const char* p, const char* end, char* outBuf, size_t outCap) {
    if (p >= end || *p != '"') {
        return nullptr;
    }
    ++p;
    size_t idx = 0;
    while (p < end) {
        char c = *p++;
        if (c == '"') {
            if (outBuf && outCap > 0) {
                outBuf[idx < outCap ? idx : outCap - 1] = '\0';
            }
            return p;
        }
        if (c == '\\') {
            if (p >= end) {
                return nullptr;
            }
            c = *p++;
            if (c == 'u') {
                // Skip 4 hex digits
                for (int k = 0; k < 4 && p < end; ++k) ++p;
                c = '?';
            }
        }
        if (outBuf && idx + 1 < outCap) {
            outBuf[idx++] = c;
        }
    }
    return nullptr;
}

// Skips any JSON value (object, array, string, number, bool, null).
const char* SkipJsonValue(const char* p, const char* end, int depth = 0) {
    if (depth > 32) {
        return nullptr;
    }
    p = SkipWs(p, end);
    if (p >= end) {
        return nullptr;
    }
    if (*p == '"') {
        return ParseJsonString(p, end, nullptr, 0);
    }
    if (*p == '{') {
        ++p;
        p = SkipWs(p, end);
        if (p < end && *p == '}') return p + 1;
        while (p < end) {
            p = SkipWs(p, end);
            p = ParseJsonString(p, end, nullptr, 0);
            if (!p) return nullptr;
            p = SkipWs(p, end);
            if (p >= end || *p != ':') return nullptr;
            p = SkipJsonValue(p + 1, end, depth + 1);
            if (!p) return nullptr;
            p = SkipWs(p, end);
            if (p < end && *p == ',') { ++p; continue; }
            if (p < end && *p == '}') return p + 1;
            return nullptr;
        }
        return nullptr;
    }
    if (*p == '[') {
        ++p;
        p = SkipWs(p, end);
        if (p < end && *p == ']') return p + 1;
        while (p < end) {
            p = SkipJsonValue(p, end, depth + 1);
            if (!p) return nullptr;
            p = SkipWs(p, end);
            if (p < end && *p == ',') { ++p; continue; }
            if (p < end && *p == ']') return p + 1;
            return nullptr;
        }
        return nullptr;
    }
    // Primitive token (number, true, false, null)
    while (p < end && *p != ',' && *p != '}' && *p != ']' &&
           *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') {
        ++p;
    }
    return p;
}

// Parses a JSON integer or numeric string value (e.g. 750 or "750").
bool ParseJsonUintValue(const char* p, const char* end, uint32_t* outVal) {
    p = SkipWs(p, end);
    if (p >= end) {
        return false;
    }
    char numBuf[64] = {};
    if (*p == '"') {
        if (!ParseJsonString(p, end, numBuf, sizeof(numBuf))) {
            return false;
        }
    } else {
        size_t i = 0;
        while (p < end && i + 1 < sizeof(numBuf) &&
               ((*p >= '0' && *p <= '9') || *p == '-' || *p == '+')) {
            numBuf[i++] = *p++;
        }
        numBuf[i] = '\0';
    }
    if (numBuf[0] == '\0') {
        return false;
    }
    char* parseEnd = nullptr;
    unsigned long parsed = std::strtoul(numBuf, &parseEnd, 10);
    if (parseEnd == numBuf || *parseEnd != '\0') {
        return false;
    }
    *outVal = static_cast<uint32_t>(parsed);
    return true;
}

// Finds a key inside a JSON object starting at '{'. Returns pointer to value start.
const char* FindJsonObjectKey(const char* objStart, const char* end, const char* targetKey) {
    const char* p = SkipWs(objStart, end);
    if (p >= end || *p != '{') {
        return nullptr;
    }
    ++p;
    p = SkipWs(p, end);
    if (p < end && *p == '}') {
        return nullptr;
    }
    char keyBuf[128];
    while (p < end) {
        p = SkipWs(p, end);
        p = ParseJsonString(p, end, keyBuf, sizeof(keyBuf));
        if (!p) return nullptr;
        p = SkipWs(p, end);
        if (p >= end || *p != ':') return nullptr;
        const char* valStart = SkipWs(p + 1, end);
        if (std::strcmp(keyBuf, targetKey) == 0) {
            return valStart;
        }
        p = SkipJsonValue(valStart, end, 0);
        if (!p) return nullptr;
        p = SkipWs(p, end);
        if (p < end && *p == ',') {
            ++p;
            continue;
        }
        break;
    }
    return nullptr;
}

bool ExtractHeapSizeFromConfigJson(const char* json, size_t len, uint32_t* outMb) {
    const char* end = json + len;
    // Skip optional UTF-8 BOM
    if (len >= 3 &&
        static_cast<unsigned char>(json[0]) == 0xEF &&
        static_cast<unsigned char>(json[1]) == 0xBB &&
        static_cast<unsigned char>(json[2]) == 0xBF) {
        json += 3;
    }

    // 1. Standard section form: { "heap_adjuster": { "heap_size_mb": 750 } }
    if (const char* sec = FindJsonObjectKey(json, end, "heap_adjuster")) {
        if (const char* val = FindJsonObjectKey(sec, end, "heap_size_mb")) {
            if (ParseJsonUintValue(val, end, outMb)) {
                return true;
            }
        }
    }

    // 2. Nested sections wrapper: { "sections": { "heap_adjuster": { "heap_size_mb": 750 } } }
    if (const char* sections = FindJsonObjectKey(json, end, "sections")) {
        if (const char* sec = FindJsonObjectKey(sections, end, "heap_adjuster")) {
            if (const char* val = FindJsonObjectKey(sec, end, "heap_size_mb")) {
                if (ParseJsonUintValue(val, end, outMb)) {
                    return true;
                }
            }
        }
    }

    // 3. Flat dotted key: { "heap_adjuster.heap_size_mb": 750 }
    if (const char* val = FindJsonObjectKey(json, end, "heap_adjuster.heap_size_mb")) {
        if (ParseJsonUintValue(val, end, outMb)) {
            return true;
        }
    }

    // 4. Flat bare key: { "heap_size_mb": 750 }
    if (const char* val = FindJsonObjectKey(json, end, "heap_size_mb")) {
        if (ParseJsonUintValue(val, end, outMb)) {
            return true;
        }
    }

    return false;
}

bool GetHostGameDirUtf8(char* outBuf, size_t outCap) {
    wchar_t exePath[MAX_PATH] = {};
    DWORD len = GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) {
        return false;
    }
    for (DWORD i = len; i > 0; --i) {
        if (exePath[i - 1] == L'\\' || exePath[i - 1] == L'/') {
            exePath[i - 1] = L'\0';
            break;
        }
    }
    int n = WideCharToMultiByte(CP_UTF8, 0, exePath, -1, outBuf, static_cast<int>(outCap), nullptr, nullptr);
    return n > 1;
}

uint32_t LoadConfiguredHeapSizeMb(const GhModInfo* mod_info) {
    char candidates[5][MAX_PATH * 2] = {};
    int count = 0;

    char gameDir[MAX_PATH * 2] = {};
    if (GetHostGameDirUtf8(gameDir, sizeof(gameDir))) {
        std::snprintf(candidates[count++], sizeof(candidates[0]), "%s\\gamehub_config.json", gameDir);
        std::snprintf(candidates[count++], sizeof(candidates[0]), "%s\\gamehub\\gamehub_config.json", gameDir);
    }
    std::snprintf(candidates[count++], sizeof(candidates[0]), "gamehub_config.json");
    if (mod_info && mod_info->userdata_dir && *mod_info->userdata_dir) {
        std::snprintf(candidates[count++], sizeof(candidates[0]), "%s\\gamehub_config.json", mod_info->userdata_dir);
    }
    if (mod_info && mod_info->mod_dir && *mod_info->mod_dir) {
        std::snprintf(candidates[count++], sizeof(candidates[0]), "%s\\gamehub_config.json", mod_info->mod_dir);
    }

    static char fileBuf[65536];
    for (int i = 0; i < count; ++i) {
        size_t fileLen = 0;
        if (!ReadFileToBuffer(candidates[i], fileBuf, sizeof(fileBuf), &fileLen)) {
            continue;
        }
        uint32_t parsedMb = 0;
        if (ExtractHeapSizeFromConfigJson(fileBuf, fileLen, &parsedMb)) {
            LogFmt(GH_LOG_INFO, "Loaded heap_size_mb=%u from %s", parsedMb, candidates[i]);
            if (parsedMb < kMinHeapSizeMb) {
                LogFmt(GH_LOG_WARN, "heap_size_mb=%u below minimum %u MiB; clamping", parsedMb, kMinHeapSizeMb);
                return kMinHeapSizeMb;
            }
            if (parsedMb > kMaxHeapSizeMb) {
                LogFmt(GH_LOG_WARN, "heap_size_mb=%u above safe maximum %u MiB; clamping", parsedMb, kMaxHeapSizeMb);
                return kMaxHeapSizeMb;
            }
            return parsedMb;
        }
        LogFmt(GH_LOG_DEBUG, "Config file %s found but has no heap_adjuster.heap_size_mb key", candidates[i]);
    }

    LogFmt(GH_LOG_INFO, "No heap_size_mb found in gamehub_config.json; using default %u MiB", kDefaultHeapSizeMb);
    return kDefaultHeapSizeMb;
}

// ============================================================================
// Safe PE executable-section pattern scanner for GTA5.exe
// ============================================================================

struct PatternDef {
    const char* name;
    const uint8_t* bytes;
    const char* mask;     // 'x' = match exact byte, '?' = wildcard
    size_t length;
    size_t immOffset;     // offset of uint32_t heap-size immediate from match start
};

// Primary Legacy pattern (b323, b1180, b2802..b3889):
//   83 C8 01             or  eax, 1
//   48 8D 0D ?? ?? ?? ?? lea rcx, [rip + disp32]
//   41 B1 01             mov r9b, 1
//   45 33 C0             xor r8d, r8d
//   BA ?? ?? ?? ??       mov edx, <heap_size_bytes>   <-- imm32 at +17
const uint8_t kPatLegacyMovEdx[] = {
    0x83, 0xC8, 0x01,
    0x48, 0x8D, 0x0D, 0x00, 0x00, 0x00, 0x00,
    0x41, 0xB1, 0x01,
    0x45, 0x33, 0xC0,
    0xBA, 0x00, 0x00, 0x00, 0x00
};
const char kMaskLegacyMovEdx[] = "xxxxxx????xxxxxxx????";

// Secondary Legacy variant where compiler emits REX prefix `41 BA` (mov r10d) or `48 BA`
// unlikely, plus standard upstream 16-byte prefix followed by `BA` check is already covered above;
// keep an Enhanced / alternative register-order pattern as fallback:
//   BA ?? ?? ?? ??       mov edx, <heap_size_bytes>   <-- imm32 at +1
//   45 31 C0             xor r8d, r8d
//   41 B1 01             mov r9b, 1
//   E8 ?? ?? ?? ??       call ...
//   48 8D 0D             lea rcx, [rip + ...]
const uint8_t kPatAltOrderMovEdx[] = {
    0xBA, 0x00, 0x00, 0x00, 0x00,
    0x45, 0x31, 0xC0,
    0x41, 0xB1, 0x01,
    0xE8, 0x00, 0x00, 0x00, 0x00,
    0x48, 0x8D, 0x0D
};
const char kMaskAltOrderMovEdx[] = "x????xxxxxxx????xxx";

const PatternDef kHeapPatterns[] = {
    {
        "legacy_alloc0_mov_edx",
        kPatLegacyMovEdx,
        kMaskLegacyMovEdx,
        sizeof(kPatLegacyMovEdx),
        17u
    },
    {
        "alt_alloc0_mov_edx",
        kPatAltOrderMovEdx,
        kMaskAltOrderMovEdx,
        sizeof(kPatAltOrderMovEdx),
        1u
    }
};

bool IsReadableRegion(const uint8_t* addr, size_t size) {
    MEMORY_BASIC_INFORMATION mbi{};
    if (VirtualQuery(addr, &mbi, sizeof(mbi)) == 0) {
        return false;
    }
    if (mbi.State != MEM_COMMIT) {
        return false;
    }
    DWORD prot = mbi.Protect & 0xFFu;
    if (prot == PAGE_NOACCESS || (mbi.Protect & PAGE_GUARD) != 0) {
        return false;
    }
    uintptr_t regionEnd = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    uintptr_t reqEnd = reinterpret_cast<uintptr_t>(addr) + size;
    return reqEnd <= regionEnd && reqEnd >= reinterpret_cast<uintptr_t>(addr);
}

bool IsPlausibleHeapSizeBytes(uint32_t value) {
    if (value < kMinPlausibleOldBytes || value > kMaxPlausibleOldBytes) {
        return false;
    }
    // Vanilla and previously-patched heap sizes are exact multiples of 1 MiB.
    return (value % kBytesPerMiB) == 0;
}

struct PatchMatch {
    uint8_t* immAddress;
    const char* patternName;
    uintptr_t imageBase;
    uint32_t oldBytes;
};

bool ScanMainModuleForHeapImmediate(PatchMatch* outMatch) {
    HMODULE hMain = GetModuleHandleW(nullptr);
    if (!hMain) {
        return false;
    }

    auto* base = reinterpret_cast<uint8_t*>(hMain);
    if (!IsReadableRegion(base, sizeof(IMAGE_DOS_HEADER))) {
        return false;
    }
    auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0 || dos->e_lfanew > 0x10000) {
        return false;
    }

    auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    if (!IsReadableRegion(reinterpret_cast<const uint8_t*>(nt), sizeof(IMAGE_NT_HEADERS64)) ||
        nt->Signature != IMAGE_NT_SIGNATURE) {
        return false;
    }

    const uint32_t sizeOfImage = nt->OptionalHeader.SizeOfImage;
    const uint16_t numSections = nt->FileHeader.NumberOfSections;
    const auto* sections = IMAGE_FIRST_SECTION(nt);
    if (!IsReadableRegion(reinterpret_cast<const uint8_t*>(sections), sizeof(IMAGE_SECTION_HEADER) * numSections)) {
        return false;
    }

    for (const PatternDef& pat : kHeapPatterns) {
        for (uint16_t s = 0; s < numSections; ++s) {
            const IMAGE_SECTION_HEADER& sec = sections[s];
            const bool isExec = (sec.Characteristics & (IMAGE_SCN_MEM_EXECUTE | IMAGE_SCN_CNT_CODE)) != 0;
            if (!isExec) {
                continue;
            }
            const uint32_t secRva = sec.VirtualAddress;
            const uint32_t secSize = sec.Misc.VirtualSize ? sec.Misc.VirtualSize : sec.SizeOfRawData;
            if (secRva >= sizeOfImage || secSize < pat.length) {
                continue;
            }
            const uint32_t boundedSize = (secRva + secSize > sizeOfImage) ? (sizeOfImage - secRva) : secSize;
            if (boundedSize < pat.length) {
                continue;
            }

            uint8_t* secStart = base + secRva;
            uint8_t* cursor = secStart;
            uint8_t* secEnd = secStart + boundedSize;

            // Walk page-by-page using VirtualQuery so unreadable gaps can never fault.
            while (cursor < secEnd) {
                MEMORY_BASIC_INFORMATION mbi{};
                if (VirtualQuery(cursor, &mbi, sizeof(mbi)) == 0 || mbi.RegionSize == 0) {
                    break;
                }
                uint8_t* regionEnd = reinterpret_cast<uint8_t*>(mbi.BaseAddress) + mbi.RegionSize;
                if (regionEnd > secEnd) {
                    regionEnd = secEnd;
                }

                const DWORD prot = mbi.Protect & 0xFFu;
                const bool readable =
                    (mbi.State == MEM_COMMIT) &&
                    (prot != PAGE_NOACCESS) &&
                    ((mbi.Protect & PAGE_GUARD) == 0);

                if (readable && static_cast<size_t>(regionEnd - cursor) >= pat.length) {
                    const size_t limit = static_cast<size_t>(regionEnd - cursor) - pat.length + 1u;
                    for (size_t i = 0; i < limit; ++i) {
                        if (cursor[i] != pat.bytes[0]) {
                            continue;
                        }
                        bool matched = true;
                        for (size_t j = 1; j < pat.length; ++j) {
                            if (pat.mask[j] == 'x' && cursor[i + j] != pat.bytes[j]) {
                                matched = false;
                                break;
                            }
                        }
                        if (!matched) {
                            continue;
                        }

                        uint8_t* immPtr = cursor + i + pat.immOffset;
                        uint32_t currentVal = 0;
                        std::memcpy(&currentVal, immPtr, sizeof(currentVal));
                        if (!IsPlausibleHeapSizeBytes(currentVal)) {
                            LogFmt(
                                GH_LOG_DEBUG,
                                "Skipping implausible candidate for %s at 0x%p (val=0x%08X)",
                                pat.name,
                                static_cast<void*>(immPtr),
                                currentVal
                            );
                            continue;
                        }

                        outMatch->immAddress = immPtr;
                        outMatch->patternName = pat.name;
                        outMatch->imageBase = reinterpret_cast<uintptr_t>(base);
                        outMatch->oldBytes = currentVal;
                        return true;
                    }
                }

                if (regionEnd <= cursor) {
                    break;
                }
                cursor = regionEnd;
            }
        }
    }

    return false;
}

void ApplyHeapPatch(uint32_t targetMb) {
    PatchMatch match{};
    if (!ScanMainModuleForHeapImmediate(&match)) {
        LogFmt(
            GH_LOG_WARN,
            "Heap allocator initializer pattern not found in host executable (target=%u MiB); skipping patch safely",
            targetMb
        );
        return;
    }

    const uint32_t oldMb = match.oldBytes / kBytesPerMiB;
    const uint32_t targetBytes = targetMb * kBytesPerMiB;
    const uintptr_t va = reinterpret_cast<uintptr_t>(match.immAddress);
    const uintptr_t rva = va - match.imageBase;

    if (match.oldBytes == targetBytes) {
        LogFmt(
            GH_LOG_INFO,
            "Matched %s at VA=0x%llX (RVA=0x%llX): heap size already %u MiB (0x%08X), no write needed",
            match.patternName,
            static_cast<unsigned long long>(va),
            static_cast<unsigned long long>(rva),
            oldMb,
            match.oldBytes
        );
        return;
    }

    DWORD oldProtect = 0;
    if (!VirtualProtect(match.immAddress, sizeof(uint32_t), PAGE_EXECUTE_READWRITE, &oldProtect)) {
        LogFmt(
            GH_LOG_ERROR,
            "VirtualProtect failed at VA=0x%llX (RVA=0x%llX), GetLastError=%lu",
            static_cast<unsigned long long>(va),
            static_cast<unsigned long long>(rva),
            static_cast<unsigned long>(GetLastError())
        );
        return;
    }

    std::memcpy(match.immAddress, &targetBytes, sizeof(targetBytes));
    FlushInstructionCache(GetCurrentProcess(), match.immAddress, sizeof(targetBytes));

    DWORD dummyProtect = 0;
    VirtualProtect(match.immAddress, sizeof(uint32_t), oldProtect, &dummyProtect);

    LogFmt(
        GH_LOG_INFO,
        "Patched GTA V game heap via %s at VA=0x%llX (RVA=0x%llX): %u MiB (0x%08X) -> %u MiB (0x%08X)",
        match.patternName,
        static_cast<unsigned long long>(va),
        static_cast<unsigned long long>(rva),
        oldMb,
        match.oldBytes,
        targetMb,
        targetBytes
    );
}

} // namespace

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID lpReserved) {
    (void)lpReserved;
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hModule);
    }
    return TRUE;
}

extern "C" GH_EXPORT int32_t GH_CALL gh_mod_init(const GhHostApi* host, const GhModInfo* mod_info) {
    if (!host || host->api_version < GH_MOD_API_VERSION) {
        return -1;
    }
    if (g_initialized) {
        return 0;
    }

    g_host = host;
    g_initialized = true;

    LogFmt(
        GH_LOG_INFO,
        "Initializing HeapAdjuster (GameHub Native ABI v%u, game=%s, version=%s)",
        host->api_version,
        (host->get_game_id && host->get_game_id()) ? host->get_game_id() : "unknown",
        (host->get_game_version && host->get_game_version()) ? host->get_game_version() : "unknown"
    );

    const uint32_t heapSizeMb = LoadConfiguredHeapSizeMb(mod_info);
    ApplyHeapPatch(heapSizeMb);
    return 0;
}

extern "C" GH_EXPORT void GH_CALL gh_mod_shutdown(void) {
    if (!g_initialized) {
        return;
    }
    LogMsg(GH_LOG_INFO, "HeapAdjuster shutting down");
    g_initialized = false;
    g_host = nullptr;
}
