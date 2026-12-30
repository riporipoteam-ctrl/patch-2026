// Prepared 2026-12-28, finalized 2026-12-30 for the update on top of
// a2f5021 (PR #22). Drop in as 2026Patch/src/RR/Patching/DiscordPresence.inc,
// include it from Patches.cpp right after PatchesBase.inc (so it sits inside
// namespace RR::Patches with Log/LogVerbose in scope), and call
// DiscordPresence::Start(settings.discordRichPresence) in Initialize() only
// after MH_ApplyQueued() succeeds (hookReady). Room state: forward-declare
// SetInRoom in PatchesBase.inc before TransportConnected and call it from
// the Tachyon connected/disconnected/failure callbacks. Then format.ps1 +
// Windows CI build. Syntax-checked with Win32 stubs 2026-12-30; the real
// proof is the Windows CI build + Discord screenshot on a player PC.
//
// Discord Rich Presence over the local IPC pipe (the same unauthenticated
// transport Discord documents for Rich Presence without authentication).
// No bot token, no client secret, no OAuth: the application id is public.
// Everything runs on one below-normal-priority thread started after hooks
// are live, delayed past startup; Discord absent/closed/erroring is a
// silent no-op with capped-backoff retry. Nothing here touches IL2CPP,
// hooks, or the request path, so it cannot regress startup or frame time.
#include <ctime>

namespace DiscordPresence {
    static constexpr const char* kApplicationId = "1587218974498885677";
    // Must match the Rich Presence art-asset key uploaded in the Developer
    // Portal for the exact snow logo (keys are lowercased by Discord).
    static constexpr const char* kLargeImageKey = "flux-rec-snow-logo";
    static constexpr DWORD kReconnectMs = 30000;
    static constexpr ULONGLONG kMinUpdateMs = 15000; // Discord rate limit
    static constexpr size_t kMaxFrameBytes = 64 * 1024;

    // Only real, verified values may be published. Empty strings and a
    // party without id+size+max are omitted from the payload, never faked.
    struct Presence {
        std::string details;
        std::string state;
        std::string partyId;
        int partySize = 0;
        int partyMax = 0;
    };
    static std::mutex presenceLock;
    static Presence presence;
    static std::atomic<bool> started{false};
    static std::atomic<bool> dirty{false};
    static HANDLE updateEvent = nullptr;
    static long long sessionStartUnix = 0;
    static unsigned long nonceCounter = 0;

    static std::string JsonEscape(const std::string& value) {
        std::string out;
        out.reserve(value.size() + 8);
        for (unsigned char c : value) {
            switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char hex[8];
                    _snprintf_s(hex, sizeof(hex), _TRUNCATE, "\\u%04x", c);
                    out += hex;
                } else {
                    out += static_cast<char>(c); // UTF-8 passes through
                }
            }
        }
        return out;
    }
    static std::string ActivityJson() {
        Presence snapshot;
        {
            std::lock_guard<std::mutex> guard(presenceLock);
            snapshot = presence;
        }
        std::string activity = "{\"name\":\"Flux Rec\",\"type\":0,\"instance\":true";
        if (!snapshot.details.empty()) {
            activity += ",\"details\":\"" + JsonEscape(snapshot.details) + "\"";
        }
        if (!snapshot.state.empty()) {
            activity += ",\"state\":\"" + JsonEscape(snapshot.state) + "\"";
        }
        activity += ",\"timestamps\":{\"start\":" + std::to_string(sessionStartUnix) + "}";
        activity += ",\"assets\":{\"large_image\":\"";
        activity += kLargeImageKey;
        activity += "\",\"large_text\":\"Flux Rec\"}";
        if (!snapshot.partyId.empty() && snapshot.partySize > 0 &&
            snapshot.partyMax >= snapshot.partySize) {
            activity += ",\"party\":{\"id\":\"" + JsonEscape(snapshot.partyId) +
                        "\",\"size\":[" + std::to_string(snapshot.partySize) + "," +
                        std::to_string(snapshot.partyMax) + "]}";
        }
        activity += ",\"buttons\":[{\"label\":\"Play Flux Rec\","
                    "\"url\":\"https://flux.sitey.my\"}]}";
        return "{\"cmd\":\"SET_ACTIVITY\",\"nonce\":\"flux-" +
               std::to_string(GetCurrentProcessId()) + "-" +
               std::to_string(++nonceCounter) + "\",\"args\":{\"pid\":" +
               std::to_string(GetCurrentProcessId()) + ",\"activity\":" + activity + "}}";
    }
    // One overlapped write with a bounded wait; false means drop the pipe.
    static bool WriteFrame(HANDLE pipe, uint32_t opcode, const std::string& payload) {
        std::string frame(8, '\0');
        memcpy(&frame[0], &opcode, 4);
        const uint32_t length = static_cast<uint32_t>(payload.size());
        memcpy(&frame[4], &length, 4);
        frame += payload;
        OVERLAPPED overlapped{};
        overlapped.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!overlapped.hEvent) {
            return false;
        }
        DWORD written = 0;
        bool ok = WriteFile(pipe, frame.data(), static_cast<DWORD>(frame.size()), &written,
                            &overlapped) != FALSE;
        if (!ok && GetLastError() == ERROR_IO_PENDING) {
            ok = WaitForSingleObject(overlapped.hEvent, 5000) == WAIT_OBJECT_0 &&
                 GetOverlappedResult(pipe, &overlapped, &written, FALSE) != FALSE;
            if (!ok) {
                CancelIoEx(pipe, &overlapped);
            }
        }
        CloseHandle(overlapped.hEvent);
        return ok && written == frame.size();
    }
    struct PipeReader {
        HANDLE pipe = INVALID_HANDLE_VALUE;
        OVERLAPPED overlapped{};
        char buffer[4096]{};
        std::string pending;
        bool Begin() {
            overlapped = OVERLAPPED{};
            overlapped.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
            if (!overlapped.hEvent) {
                return false;
            }
            DWORD read = 0;
            if (ReadFile(pipe, buffer, sizeof(buffer), &read, &overlapped)) {
                pending.append(buffer, read);
                return true; // completed inline; event stays signaled via Finish
            }
            return GetLastError() == ERROR_IO_PENDING;
        }
        // Call only after overlapped.hEvent signals. False = pipe is dead.
        bool Finish() {
            DWORD read = 0;
            const bool ok = GetOverlappedResult(pipe, &overlapped, &read, FALSE) != FALSE;
            CloseHandle(overlapped.hEvent);
            overlapped.hEvent = nullptr;
            if (ok && read) {
                pending.append(buffer, read);
            }
            return ok && read > 0;
        }
        void Cancel() {
            if (overlapped.hEvent) {
                CancelIoEx(pipe, &overlapped);
                DWORD ignored = 0;
                GetOverlappedResult(pipe, &overlapped, &ignored, TRUE);
                CloseHandle(overlapped.hEvent);
                overlapped.hEvent = nullptr;
            }
        }
    };
    // Drain complete frames from pending. Returns false on CLOSE/garbage.
    // Sets ready on the READY dispatch; answers PING with PONG.
    static bool DrainFrames(HANDLE pipe, std::string& pending, bool& ready) {
        while (pending.size() >= 8) {
            uint32_t opcode = 0, length = 0;
            memcpy(&opcode, pending.data(), 4);
            memcpy(&length, pending.data() + 4, 4);
            if (length > kMaxFrameBytes) {
                return false;
            }
            if (pending.size() < 8 + length) {
                return true; // wait for the rest
            }
            const std::string payload = pending.substr(8, length);
            pending.erase(0, 8 + length);
            if (opcode == 2) { // CLOSE
                return false;
            }
            if (opcode == 3) { // PING -> PONG, echo payload
                if (!WriteFrame(pipe, 4, payload)) {
                    return false;
                }
            } else if (opcode == 1 && payload.find("\"evt\":\"READY\"") != std::string::npos) {
                ready = true;
            } else if (opcode == 1 && payload.find("\"evt\":\"ERROR\"") != std::string::npos) {
                LogVerbose("[Discord] RPC error frame (presence not set)");
            }
        }
        return true;
    }
    static HANDLE ConnectPipe() {
        for (int index = 0; index < 10; ++index) {
            wchar_t name[64];
            _snwprintf_s(name, sizeof(name) / sizeof(name[0]), _TRUNCATE,
                         L"\\\\.\\pipe\\discord-ipc-%d", index);
            HANDLE pipe = CreateFileW(name, GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                                      OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
            if (pipe != INVALID_HANDLE_VALUE) {
                return pipe;
            }
            if (GetLastError() == ERROR_PIPE_BUSY && WaitNamedPipeW(name, 100)) {
                --index; // retry the busy instance once it frees
            }
        }
        return INVALID_HANDLE_VALUE;
    }
    static void Session(HANDLE pipe) {
        const std::string handshake =
            std::string("{\"v\":1,\"client_id\":\"") + kApplicationId + "\"}";
        if (!WriteFrame(pipe, 0, handshake)) {
            return;
        }
        PipeReader reader;
        reader.pipe = pipe;
        bool ready = false;
        bool sent = false;
        ULONGLONG lastSent = 0;
        const ULONGLONG deadline = GetTickCount64() + 5000;
        if (!reader.Begin()) {
            return;
        }
        for (;;) {
            if (ready && (!sent || (dirty.load(std::memory_order_relaxed) &&
                                    GetTickCount64() - lastSent >= kMinUpdateMs))) {
                if (!WriteFrame(pipe, 1, ActivityJson())) {
                    break;
                }
                if (!sent) {
                    Log("[Discord] Rich Presence set (Playing Flux Rec)");
                }
                sent = true;
                lastSent = GetTickCount64();
                dirty.store(false, std::memory_order_relaxed);
                ResetEvent(updateEvent);
            }
            DWORD waitMs = ready ? 1000 : 250;
            if (sent && dirty.load(std::memory_order_relaxed)) {
                const ULONGLONG elapsed = GetTickCount64() - lastSent;
                if (elapsed < kMinUpdateMs) {
                    waitMs = static_cast<DWORD>(kMinUpdateMs - elapsed);
                }
            }
            HANDLE waits[2] = {reader.overlapped.hEvent, updateEvent};
            const DWORD result = WaitForMultipleObjects(2, waits, FALSE, waitMs);
            if (result == WAIT_OBJECT_0) {
                if (!reader.Finish() || !DrainFrames(pipe, reader.pending, ready)) {
                    break;
                }
                if (!reader.Begin()) {
                    break;
                }
            } else if (result == WAIT_TIMEOUT && !ready && GetTickCount64() > deadline) {
                break; // handshake never completed; retry on a fresh pipe
            } else if (result == WAIT_FAILED) {
                break;
            }
            // WAIT_OBJECT_0+1 (update) and timeouts just re-loop: the send
            // gate above enforces the 15 s rate limit and coalesces bursts.
        }
        reader.Cancel();
    }
    static DWORD WINAPI Worker(void*) {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        Sleep(5000); // never compete with game startup/loading
        for (;;) {
            HANDLE pipe = ConnectPipe();
            if (pipe != INVALID_HANDLE_VALUE) {
                Session(pipe);
                CloseHandle(pipe); // closing the pipe clears the presence
                LogVerbose("[Discord] pipe closed; will retry");
            }
            Sleep(kReconnectMs); // Discord absent is normal, stay silent
        }
    }
    // Thread-safe; call only with real values (see Presence). Coalesced to
    // at most one SET_ACTIVITY per 15 s by the worker.
    static void Update(const Presence& next) {
        {
            std::lock_guard<std::mutex> guard(presenceLock);
            presence = next;
        }
        dirty.store(true, std::memory_order_relaxed);
        if (updateEvent) {
            SetEvent(updateEvent);
        }
    }
    // Room join/leave from the existing Tachyon transport callbacks (the
    // only verified in-room signal; no room name or party data exists, so
    // details/party stay empty rather than invented). Dorm/title screen is
    // the empty state. Shutdown needs no hook: process exit closes the
    // pipe and Discord clears the presence.
    // Non-static: forward-declared in PatchesBase.inc before the Tachyon
    // callbacks, which are defined before this file is included.
    void SetInRoom(bool inRoom) {
        Presence next;
        if (inRoom) {
            next.state = "In a room";
        }
        Update(next);
    }
    static void Start(bool enabled) {
        if (!enabled || started.exchange(true)) {
            return;
        }
        wchar_t killSwitch[8]{};
        if (GetEnvironmentVariableW(L"FLUXREC_DISABLE_DISCORD_RP", killSwitch, 8) &&
            killSwitch[0] == L'1') {
            Log("[Discord] Rich Presence disabled by FLUXREC_DISABLE_DISCORD_RP");
            return;
        }
        sessionStartUnix = static_cast<long long>(time(nullptr));
        updateEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!updateEvent) {
            return;
        }
        const HANDLE thread = CreateThread(nullptr, 0, Worker, nullptr, 0, nullptr);
        if (thread) {
            CloseHandle(thread); // process-lifetime, like the rest of the DLL
        } else {
            LogVerbose("[Discord] worker thread failed to start");
        }
    }
}
