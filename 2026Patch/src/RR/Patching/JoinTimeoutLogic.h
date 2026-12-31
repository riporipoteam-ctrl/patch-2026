#pragma once
// Step 6 (laptop join data-timeout lane, 2026-12-31, duo-gated, NOT shipped):
// pure classification for raising BestHTTP timeouts on room-join-critical
// requests only. No dedupe, no watchdog, no held/deferred requests
// (v1.1.94 hang / v1.1.95 crash lessons): every request still goes to the
// network immediately; only its timeout ceiling may rise, fail-open.
#include <cstdint>
#include <string>

namespace JoinTimeoutLogic {

// Targets are ceilings, not overrides: a request already configured with a
// longer (or non-positive, i.e. unknown/infinite semantics) timeout is
// left byte-identical.
inline constexpr int64_t kTimeoutTargetSeconds = 60;
inline constexpr int64_t kConnectTimeoutTargetSeconds = 30;
inline constexpr int64_t kTicksPerSecond = 10000000LL; // TimeSpan ticks

inline bool StartsWith(const std::string& s, const char* prefix) {
    const std::string p(prefix);
    return s.size() >= p.size() && s.compare(0, p.size(), p) == 0;
}

// "/rooms/<digits>" optionally followed by exactly `rest`.
inline bool RoomIdPath(const std::string& path, const char* rest) {
    const std::string head = "/rooms/";
    if (!StartsWith(path, head.c_str())) {
        return false;
    }
    size_t pos = head.size();
    const size_t digitsStart = pos;
    while (pos < path.size() && path[pos] >= '0' && path[pos] <= '9') {
        ++pos;
    }
    if (pos == digitsStart) {
        return false;
    }
    return path.compare(pos, std::string::npos, rest) == 0;
}

// label = first host label, lowerPath = lowercased URL path (no query).
inline bool IsJoinCritical(const std::string& label, const std::string& lowerPath) {
    if (label == "match") {
        return StartsWith(lowerPath, "/matchmake/") ||
               lowerPath == "/player/connection-info";
    }
    if (label == "rooms") {
        return lowerPath == "/photon_access_token" || RoomIdPath(lowerPath, "") ||
               RoomIdPath(lowerPath, "/experience/player") ||
               RoomIdPath(lowerPath, "/playerdata/me");
    }
    return false;
}

inline bool IsJoinStart(const std::string& label, const std::string& lowerPath) {
    return label == "match" && StartsWith(lowerPath, "/matchmake/");
}

// New timeout in TimeSpan ticks, or 0 for "do not touch".
inline int64_t RaisedTimeoutTicks(int64_t currentTicks, int64_t targetSeconds) {
    if (currentTicks <= 0 || targetSeconds <= 0) {
        return 0;
    }
    const int64_t targetTicks = targetSeconds * kTicksPerSecond;
    return currentTicks < targetTicks ? targetTicks : 0;
}

} // namespace JoinTimeoutLogic
