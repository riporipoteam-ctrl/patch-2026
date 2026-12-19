#pragma once
#include <windows.h>
#include <bcrypt.h>
#include <cstring>
#include <string>
#pragma comment(lib, "bcrypt.lib")

namespace RR::BuildGuard {
    struct ModuleFingerprint {
        const wchar_t* name;
        const char* hash;
    };

    // The loaded DLL and injector use the same exact three-module boundary.
    // Version labels alone cannot authorize RVAs; even one changed module must
    // fail closed. Adding a client requires re-deriving addresses and layouts.
    inline constexpr ModuleFingerprint SupportedModules[] = {
        {L"GameAssembly.dll", "A6D90770CDFDA4043EADB278A16198ED0907C3BA2AC09BC37D06CD4DD22A1D84"},
        {L"Referee.dll", "5868C90A7C67757F3B678AA356CBD933D646C9749E0ACAA31B7DCC9EAEE12EAD"},
        {L"UnityPlayer.dll", "30F4A99C49566B2C5045469B5A39572DD2298ADC31F7FE2BC39D8BB8FC9D75BB"}};

    // Hash the on-disk module before using fingerprint-specific runtime addresses.
    inline bool HashPath(const wchar_t* path, char (&actual)[65]) {
        actual[0] = 0;
        actual[64] = 0;
        HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                                  OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        if (file == INVALID_HANDLE_VALUE) {
            return false;
        }
        BCRYPT_ALG_HANDLE algorithm = nullptr;
        BCRYPT_HASH_HANDLE hash = nullptr;
        bool ok = BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0;
        if (ok) {
            ok = BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0) >= 0;
        }
        unsigned char buffer[65536];
        DWORD count = 0;
        while (ok) {
            if (!ReadFile(file, buffer, sizeof(buffer), &count, nullptr)) {
                ok = false;
                break;
            }
            if (!count) {
                break;
            }
            ok = BCryptHashData(hash, buffer, count, 0) >= 0;
        }
        unsigned char digest[32] = {};
        if (ok) {
            ok = BCryptFinishHash(hash, digest, sizeof(digest), 0) >= 0;
        }
        if (hash) {
            BCryptDestroyHash(hash);
        }
        if (algorithm) {
            BCryptCloseAlgorithmProvider(algorithm, 0);
        }
        CloseHandle(file);
        constexpr char hex[] = "0123456789ABCDEF";
        for (size_t i = 0; i < sizeof(digest); ++i) {
            actual[2 * i] = hex[digest[i] >> 4];
            actual[2 * i + 1] = hex[digest[i] & 15];
        }
        return ok;
    }

    inline bool MatchesPath(const wchar_t* path, const char* expected) {
        char actual[65] = {};
        return HashPath(path, actual) && strcmp(actual, expected) == 0;
    }

    inline bool MatchesFile(const wchar_t* moduleName, const char* expected) {
        wchar_t path[MAX_PATH] = {};
        HMODULE module = GetModuleHandleW(moduleName);
        DWORD pathLength = module ? GetModuleFileNameW(module, path, MAX_PATH) : 0;
        return pathLength && pathLength < MAX_PATH && MatchesPath(path, expected);
    }

    inline bool VerifyRootFingerprints(const std::wstring& root);

    // Resolve each loaded module's on-disk path rather than trusting the process
    // working directory. This checks file identity, not a hash of relocated code
    // pages; hook-specific runtime invariants still need their own checks.
    inline bool SupportsLoadedClient() {
        // Resolve the installed client's folder from GameAssembly.dll; the cache
        // next to it covers every supported module, so the DLL's worker does not
        // re-hash hundreds of MB on every launch.
        wchar_t path[MAX_PATH] = {};
        HMODULE module = GetModuleHandleW(L"GameAssembly.dll");
        DWORD length = module ? GetModuleFileNameW(module, path, MAX_PATH) : 0;
        if (!length || length >= MAX_PATH) {
            return false;
        }
        std::wstring full(path, length);
        const auto separator = full.find_last_of(L"\\/");
        if (separator == std::wstring::npos) {
            return false;
        }
        return VerifyRootFingerprints(full.substr(0, separator));
    }

    // Fingerprint cache: hashing the three large client modules (GameAssembly.dll
    // is hundreds of MB) costs seconds on every launch on slow laptops. After a
    // full SHA-256 verification succeeds we remember each module's size and last
    // write time next to the install; a later launch whose files still have that
    // exact identity reuses the verified hash. Any file whose size or timestamp
    // changed is hashed again, and a mismatch still fails closed.
    inline std::wstring FingerprintCachePath(const std::wstring& root) {
        return root + L"\\.fluxrec-fingerprint-cache";
    }

    inline bool FileIdentity(const wchar_t* path, unsigned long long& size, unsigned long long& mtime) {
        WIN32_FILE_ATTRIBUTE_DATA data{};
        if (!GetFileAttributesExW(path, GetFileExInfoStandard, &data)) {
            return false;
        }
        ULARGE_INTEGER s;
        s.LowPart = data.nFileSizeLow;
        s.HighPart = data.nFileSizeHigh;
        ULARGE_INTEGER t;
        t.LowPart = data.ftLastWriteTime.dwLowDateTime;
        t.HighPart = data.ftLastWriteTime.dwHighDateTime;
        size = s.QuadPart;
        mtime = t.QuadPart;
        return true;
    }

    inline bool ReadWholeFile(const std::wstring& path, std::string& out) {
        out.clear();
        HANDLE file = CreateFileW(path.c_str(), GENERIC_READ,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                  nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) {
            return false;
        }
        char buffer[4096];
        DWORD got = 0;
        while (ReadFile(file, buffer, sizeof(buffer), &got, nullptr) && got > 0) {
            out.append(buffer, got);
            if (out.size() > 65536) {
                break;
            }
        }
        CloseHandle(file);
        return true;
    }

    inline void WriteWholeFile(const std::wstring& path, const std::string& data) {
        HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE,
                                  FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                                  CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) {
            return;
        }
        DWORD wrote = 0;
        WriteFile(file, data.data(), static_cast<DWORD>(data.size()), &wrote, nullptr);
        CloseHandle(file);
    }

    inline bool VerifyRootFingerprints(const std::wstring& root) {
        const std::wstring cachePath = FingerprintCachePath(root);
        std::string cached;
        ReadWholeFile(cachePath, cached);
        std::string next;
        bool changed = false;
        for (const auto& module : SupportedModules) {
            const std::wstring path = root + L"\\" + module.name;
            unsigned long long size = 0, mtime = 0;
            if (!FileIdentity(path.c_str(), size, mtime)) {
                return false;
            }
            std::string name;
            for (const wchar_t* p = module.name; *p; ++p) {
                name.push_back(static_cast<char>(*p));
            }
            bool cachedHit = false;
            size_t pos = 0;
            while (pos < cached.size()) {
                const size_t end = cached.find('\n', pos);
                const std::string line = cached.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
                pos = end == std::string::npos ? cached.size() : end + 1;
                // name<TAB>hash<TAB>size<TAB>mtime
                const size_t t1 = line.find('\t');
                if (t1 == std::string::npos || line.substr(0, t1) != name) {
                    continue;
                }
                const size_t t2 = line.find('\t', t1 + 1);
                const size_t t3 = t2 == std::string::npos ? std::string::npos : line.find('\t', t2 + 1);
                if (t2 == std::string::npos || t3 == std::string::npos) {
                    continue;
                }
                if (line.substr(t1 + 1, t2 - t1 - 1) != module.hash) {
                    continue;
                }
                if (line.substr(t2 + 1, t3 - t2 - 1) == std::to_string(size) &&
                    line.substr(t3 + 1) == std::to_string(mtime)) {
                    cachedHit = true;
                    break;
                }
            }
            if (!cachedHit) {
                char actual[65] = {};
                if (!HashPath(path.c_str(), actual) || strcmp(actual, module.hash) != 0) {
                    return false;
                }
                changed = true;
            }
            next += name;
            next += '\t';
            next += module.hash;
            next += '\t';
            next += std::to_string(size);
            next += '\t';
            next += std::to_string(mtime);
            next += '\n';
        }
        if (changed || cached != next) {
            WriteWholeFile(cachePath, next);
        }
        return true;
    }

    // Fast path for the injector: uses the fingerprint cache when each module's
    // size and timestamp are unchanged, otherwise hashes and rewrites it.
    inline bool SupportsInstallation(const std::wstring& root) {
        return VerifyRootFingerprints(root);
    }
}
