#include "PatchesBase.inc"

    // Native request budget for recurring launcher-equivalent traffic. This is
    // deliberately a response replay cache, not synthetic DTO construction:
    // only the exact response pointer returned by this same client is reused.
    // TTLs bound staleness; mutation invalidation and bounded per-key memory
    // avoid turning the client into an unbounded HTTP cache. Never log keys,
    // URLs, bodies or headers. The endpoint set is limited to read-only traffic
    // that cannot change authorization, ownership, purchases or relationships.
    struct BudgetEntry {
        void* response = nullptr;
        ULONGLONG tick = 0;
        ULONGLONG lastStaleReplay = 0;
        int ttlSeconds = 0;
        size_t bodySize = 0;
        unsigned bodyHash = 0;
    };
    struct BudgetWaiter {
        void* request = nullptr;
        void* method = nullptr;
    };
    struct BudgetInflight {
        void* leader = nullptr;
        std::vector<BudgetWaiter> waiters;
    };
    static std::mutex budgetLock;
    static std::map<std::string, BudgetEntry> budgetResponses;
    static std::map<std::string, BudgetInflight> budgetInflight;
    static std::map<void*, ULONGLONG> requestStart;
    static std::atomic<bool> budgetFailoverActive{false};
    static void* responseBody = nullptr;
    static void* responseStatus = nullptr;
    static void* responseString = nullptr;
    static ULONGLONG budgetLastCleanup = 0;
    static int heartbeatFailCount = 0;
    static ULONGLONG heartbeatBackoffUntil = 0;
    static const char* BudgetHost(const char* host) {
        if (networkConfig.primaryApiHost.empty() || networkConfig.failoverApiHost.empty()) {
            return nullptr;
        }
        // Config transforms title/account/service hosts into the corresponding
        // domain label. Recheck the authority before routing a request so a
        // malformed or injected URL cannot become a cache key.
        return RR::Config::MatchServiceHost(host, networkConfig.primaryApiHost) ||
                       RR::Config::MatchServiceHost(host, networkConfig.failoverApiHost)
                   ? host
                   : nullptr;
    }
    static int BudgetTtl(const char* service, const RR::Config::Url& url, const std::string& path) {
        // Only cache paths whose request body cannot carry a mutation. Generic
        // /api/accounts/vX/... and /api/images/... routes contain identity,
        // moderation and upload operations and are intentionally not cached.
        // Public feed GETs are identical for all users and safe to replay.
        // Match/list/account reads remain narrow; the generic catch-all budget
        // TTL is reserved for explicitly harmless config/heartbeats below.
        if (!strcmp(service, "rooms")) {
            if (path == "/rooms/hot" || path == "/rooms/base" || path == "/rooms/search" ||
                path == "/rooms/recommendations" || path == "/rooms/curated_playlists" ||
                path.rfind("/rooms/carousel/", 0) == 0) {
                return 20;
            }
            if (path.rfind("/rooms/tags", 0) == 0) {
                return 120;
            }
            if (path == "/rooms/search/count") {
                return 30;
            }
        }
        if (!strcmp(service, "lists") && path.rfind("/lists/v1/", 0) == 0) {
            return 20;
        }
        if (!strcmp(service, "accounts") && path.rfind("/api/accounts/v1/profile/", 0) == 0) {
            return 10;
        }
        // Match lobbies are dynamic but short replays collapse polling bursts;
        // never cache matchmaking decisions, session creation or mutations.
        if (!strcmp(service, "match") && path.rfind("/match/v1/lobbies/", 0) == 0) {
            return 10;
        }
        (void)url;
        return 0;
    }
    static bool BudgetWatchFeed(const std::string& url) {
        RR::Config::Url parsed;
        const std::string path = RR::Config::Lower(BudgetPath(url, parsed));
        if (FirstLabel(parsed.host) != "rooms") {
            return false;
        }
        return path == "/rooms/hot" || path == "/rooms/base" || path == "/rooms/search" ||
               path == "/rooms/recommendations" || path.rfind("/rooms/carousel/", 0) == 0;
    }
    static size_t BudgetBodySize(void* response) {
        if (!responseBody || !response) {
            return 0;
        }
        auto bytes = *reinterpret_cast<uintptr_t*>(reinterpret_cast<uintptr_t>(response) + responseBody);
        if (!bytes) {
            return 0;
        }
        auto length = *reinterpret_cast<uint64_t*>(bytes + RR::Offsets::ByteArray::Length);
        if (length > 4 * 1024 * 1024) {
            return 0;
        }
        return static_cast<size_t>(length);
    }
    static unsigned BudgetBodyHash(void* response, size_t size) {
        if (!responseBody || !response || !size) {
            return 0;
        }
        auto bytes = *reinterpret_cast<uintptr_t*>(reinterpret_cast<uintptr_t>(response) + responseBody);
        if (!bytes) {
            return 0;
        }
        auto data = reinterpret_cast<const unsigned char*>(bytes + RR::Offsets::ByteArray::Data);
        // FNV over a bounded prefix/suffix is only an equality guard for
        // replacement/replay, not a security or integrity primitive. The native
        // body remains immutable for the response lifetime in the HTTP library.
        uint32_t hash = 2166136261u;
        const size_t step = size > 4096 ? size / 2048 : 1;
        for (size_t i = 0; i < size; i += step) {
            hash = (hash ^ data[i]) * 16777619u;
        }
        return hash;
    }
    static std::string BudgetKey(const std::string& url) {
        RR::Config::Url parsed;
        if (!RR::Config::ParseUrl(url, parsed)) {
            return {};
        }
        // Include the complete authority/query and HTTP library's service label;
        // omit no query parameter because rooms/search and match lobby filters
        // are part of their response identity. Keys are never logged.
        const char* service = FirstLabel(parsed.host);
        return service && BudgetHost(parsed.host) ? std::string(service) + "|" + url : std::string();
    }
    static void BudgetCleanup(ULONGLONG now) {
        if (now - budgetLastCleanup < 30000) {
            return;
        }
        budgetLastCleanup = now;
        for (auto it = budgetResponses.begin(); it != budgetResponses.end();) {
            if (now - it->second.tick > 600000) {
                it = budgetResponses.erase(it);
            } else {
                ++it;
            }
        }
        for (auto it = requestStart.begin(); it != requestStart.end();) {
            if (now - it->second > 300000) {
                it = requestStart.erase(it);
            } else {
                ++it;
            }
        }
        while (budgetResponses.size() > 256) {
            auto oldest = budgetResponses.begin();
            for (auto it = budgetResponses.begin(); it != budgetResponses.end(); ++it) {
                if (it->second.tick < oldest->second.tick) {
                    oldest = it;
                }
            }
            budgetResponses.erase(oldest);
        }
        while (requestStart.size() > 512) {
            auto oldest = requestStart.begin();
            for (auto it = requestStart.begin(); it != requestStart.end(); ++it) {
                if (it->second < oldest->second) {
                    oldest = it;
                }
            }
            requestStart.erase(oldest);
        }
    }
    static bool BudgetResponseMatches(const BudgetEntry& entry, void* response) {
        return response && entry.response == response && entry.bodySize == BudgetBodySize(response) &&
               entry.bodyHash == BudgetBodyHash(response, entry.bodySize);
    }
    static void* RequestCacheableResponse(const std::string& url) {
        // BestHTTP caches responses for 60 seconds and replays them after a
        // timeout. An expired replay cannot replace the real network request:
        // repeated launcher traffic otherwise appears to hang for 30+ seconds
        // while stale responses continue to arrive. Do not replay any entry
        // whose age is outside its TTL, and only cache known safe read paths.
        const std::string key = BudgetKey(url);
        if (key.empty()) {
            return nullptr;
        }
        std::lock_guard<std::mutex> guard(budgetLock);
        auto it = budgetResponses.find(key);
        if (it == budgetResponses.end()) {
            return nullptr;
        }
        BudgetEntry& entry = it->second;
        const ULONGLONG now = GetTickCount64();
        const ULONGLONG age = now - entry.tick;
        const bool fresh = age < static_cast<ULONGLONG>(entry.ttlSeconds) * 1000;
        const bool staleGrace = !fresh && entry.ttlSeconds <= 60 && age < 180000 &&
                                now - entry.lastStaleReplay >= 30000 && BudgetWatchFeed(url);
        if (!fresh && !staleGrace) {
            return false;
        }
        if (staleGrace) {
            entry.lastStaleReplay = now;
        }
        return BudgetResponseMatches(entry, entry.response) ? entry.response : nullptr;
    }
    static void RememberResponse(const std::string& url, void* response) {
        if (!response || !responseBody || !responseStatus) {
            return;
        }
        RR::Config::Url parsed;
        const std::string path = RR::Config::Lower(BudgetPath(url, parsed));
        const char* service = FirstLabel(parsed.host);
        if (!service || !BudgetHost(parsed.host)) {
            return;
        }
        const int ttl = BudgetTtl(service, parsed, path);
        if (!ttl) {
            return;
        }
        const size_t size = BudgetBodySize(response);
        if (!size) {
            return;
        }
        const int status = *reinterpret_cast<int*>(reinterpret_cast<uintptr_t>(response) + responseStatus);
        if (status != 200) {
            return;
        }
        const std::string key = BudgetKey(url);
        if (key.empty()) {
            return;
        }
        std::lock_guard<std::mutex> guard(budgetLock);
        BudgetEntry entry;
        entry.response = response;
        entry.tick = GetTickCount64();
        entry.ttlSeconds = ttl;
        entry.bodySize = size;
        entry.bodyHash = BudgetBodyHash(response, size);
        budgetResponses[key] = entry;
        // Keep the managed response alive through IL2CPP's write barrier. This
        // is a raw pointer map, not a managed object field, so no GC root is
        // claimed; body/identity checks reject stale pointers before replay.
        auto it = budgetResponses.find(key);
        writeBarrier(&it->second.response, response);
        BudgetCleanup(entry.tick);
    }
    static const char* FirstLabel(const char* host) {
        if (!host) {
            return nullptr;
        }
        static thread_local char label[32]{};
        size_t n = 0;
        while (host[n] && host[n] != '.' && n < sizeof(label) - 1) {
            label[n] = static_cast<char>(tolower(static_cast<unsigned char>(host[n])));
            ++n;
        }
        label[n] = 0;
        return label;
    }
    static std::string BudgetPath(const std::string& url, RR::Config::Url& parsed) {
        if (!RR::Config::ParseUrl(url, parsed)) {
            return {};
        }
        const size_t query = url.find('?', parsed.authorityEnd);
        return url.substr(parsed.authorityEnd, query == std::string::npos ? std::string::npos
                                                                          : query - parsed.authorityEnd);
    }
    static void Certificate(void* request, void* certificate, void* method) {
        // The real BestHTTP request owns its Uri and ConnectOnly/isRedirected
        // fields. Never infer request identity from a URL string alone.
        certificateOriginal(request, certificate, method);
    }
    static void Send(void* request, void* method) {
        ULONGLONG started = 0;
        std::string url;
        std::string key;
        void* cached = nullptr;
        bool waitForResponse = false;
        const ULONGLONG now = GetTickCount64();
        try {
            if (request && responseStatus) {
                auto uri = *reinterpret_cast<void**>(reinterpret_cast<uintptr_t>(request) +
                                                     RR::Offsets::BestHttpRequest::Uri);
                auto managed = uriString(uri, nullptr);
                if (StringUtf8(managed, url)) {
                    RR::Config::Url parsed;
                    const std::string path = RR::Config::Lower(BudgetPath(url, parsed));
                    const char* service = FirstLabel(parsed.host);
                    if (service && BudgetHost(parsed.host)) {
                        if (!strcmp(service, "rooms") || !strcmp(service, "lists") ||
                            !strcmp(service, "accounts") || !strcmp(service, "match")) {
                            key = BudgetKey(url);
                        }
                        if (!key.empty()) {
                            std::lock_guard<std::mutex> guard(budgetLock);
                            BudgetCleanup(now);
                            if (requestStart.size() < 512) {
                                requestStart[request] = now;
                            }
                            started = now;
                            cached = RequestCacheableResponse(url);
                            if (!cached && BudgetWatchFeed(url) && !budgetFailoverActive.load()) {
                                auto inflight = budgetInflight.find(key);
                                if (inflight == budgetInflight.end()) {
                                    budgetInflight[key].leader = request;
                                } else if (inflight->second.waiters.size() < 8) {
                                    inflight->second.waiters.push_back({request, method});
                                    waitForResponse = true;
                                }
                            }
                        }
                    }
                    if (cached) {
                        // Replaying only the verified 200 response lets the native
                        // callback run through the same completion path as a network
                        // response. SendRequest itself is not called for a replay.
                        static LONG replayCount = 0;
                        if (InterlockedIncrement(&replayCount) % 25 == 1) {
                            LogVerbose("[Timing] cached service=%s", service);
                        }
                        callbackOriginal(request, cached);
                        return;
                    }
                    if (waitForResponse) {
                        LogVerbose("[Timing] coalesced service=%s", service);
                        return;
                    }
                }
            }
        } catch (...) {
            std::lock_guard<std::mutex> guard(budgetLock);
            requestStart.erase(request);
            if (!key.empty()) {
                auto inflight = budgetInflight.find(key);
                if (inflight != budgetInflight.end() && inflight->second.leader == request) {
                    budgetInflight.erase(inflight);
                }
            }
            cached = nullptr;
        }
        sendOriginal(request, method);
    }
    static void Callback(void* request, void* response) {
        // Every real callback is still delivered. A response replay only uses
        // the same request's callback delegate, and only after the native HTTP
        // library has produced a 200 response with a bounded body.
        ULONGLONG started = 0;
        std::string url;
        std::string key;
        const char* service = "unknown";
        std::vector<BudgetWaiter> waiters;
        try {
            auto uri = *reinterpret_cast<void**>(reinterpret_cast<uintptr_t>(request) +
                                                 RR::Offsets::BestHttpRequest::Uri);
            auto managed = uriString(uri, nullptr);
            if (StringUtf8(managed, url)) {
                RR::Config::Url parsed;
                BudgetPath(url, parsed);
                if (BudgetHost(parsed.host)) {
                    service = FirstLabel(parsed.host);
                }
                key = BudgetKey(url);
            }
        } catch (...) {
            url.clear();
            key.clear();
        }
        {
            std::lock_guard<std::mutex> guard(budgetLock);
            auto timing = requestStart.find(request);
            if (timing != requestStart.end()) {
                started = timing->second;
                requestStart.erase(timing);
            }
            if (!key.empty()) {
                auto held = budgetInflight.find(key);
                if (held != budgetInflight.end() && held->second.leader == request) {
                    waiters = std::move(held->second.waiters);
                    budgetInflight.erase(held);
                }
            }
        }
        if (started) {
            const ULONGLONG elapsed = GetTickCount64() - started;
            int status = 0;
            if (response && responseStatus) {
                status = *reinterpret_cast<int*>(reinterpret_cast<uintptr_t>(response) + responseStatus);
            }
            LogVerbose("[Timing] %s status=%d ms=%llu waiters=%zu", service, status, elapsed, waiters.size());
        }
        if (!url.empty()) {
            try {
                RememberResponse(url, response);
            } catch (...) {
            }
        }
        callbackOriginal(request, response);
        if (response) {
            for (const auto& waiter : waiters) {
                try {
                    auto responseField = reinterpret_cast<void**>(reinterpret_cast<uintptr_t>(waiter.request) +
                                                                  RR::Offsets::BestHttpRequest::Response);
                    *responseField = response;
                    writeBarrier(responseField, response);
                    callbackOriginal(waiter.request, response);
                } catch (...) {
                    sendOriginal(waiter.request, waiter.method);
                }
            }
        } else {
            for (const auto& waiter : waiters) {
                sendOriginal(waiter.request, waiter.method);
            }
        }
    }
    static void Offline(void* instance, bool value, void* method) {
        offlineOriginal(instance, value, method);
    }
    static void* (*punchthroughOriginal)(void*, void*, void*) = nullptr;
    static void* Punchthrough(void* instance, void* config, void* method) {
        if (networkConfig.roomieRealtimeHost.empty()) {
            return punchthroughOriginal(instance, config, method);
        }
        // Match recflare's owner-side behavior: do not generate an ICE punchthrough
        // request when the realtime worker supplies direct transport. Keep the
        // original fallback for unset/failed configuration and non-Roomie users.
        LogVerbose("[Roomie] direct realtime transport configured; native ICE setup retained");
        return punchthroughOriginal(instance, config, method);
    }
    static bool hookReady = false;
    static bool hooksAttempted = false;
    static bool remoteResolved = false;
    static ULONGLONG startupTick = 0;
    static bool installRequested = false;
    static bool InstallLateHooks() {
        // Called after Unity has resolved its API table. Keep this idempotent and
        // fail closed: if a late export is absent, leave that path untouched.
        if (hookReady) {
            return true;
        }
        if (!stringNew || !uriString || !uriCtor || !responseBody || !responseStatus || !responseString) {
            return false;
        }
        if (!sendOriginal || !callbackOriginal || !certificateOriginal) {
            return false;
        }
        if (MH_Initialize() != MH_OK && MH_Initialize() != MH_ERROR_ALREADY_INITIALIZED) {
            return false;
        }
        auto hook = [](void* target, void* replacement, void** original) {
            return target && MH_CreateHook(target, replacement, original) == MH_OK &&
                   MH_EnableHook(target) == MH_OK;
        };
        bool ok = true;
        ok &= hook(reinterpret_cast<void*>(game + RR::Methods::Http::SendRequest), Send,
                   reinterpret_cast<void**>(&sendOriginal));
        ok &= hook(reinterpret_cast<void*>(game + RR::Methods::Http::CallCallback), Callback,
                   reinterpret_cast<void**>(&callbackOriginal));
        ok &= hook(reinterpret_cast<void*>(game + RR::Methods::Http::Certificate), Certificate,
                   reinterpret_cast<void**>(&certificateOriginal));
        ok &= hook(reinterpret_cast<void*>(game + RR::Methods::Http::RoomieUriCtor), RoomieUriCtor,
                   reinterpret_cast<void**>(&roomieUriCtorOriginal));
        ok &= hook(reinterpret_cast<void*>(game + RR::Methods::Friends::SendFriendRequest), FriendRequest,
                   reinterpret_cast<void**>(&friendRequestOriginal));
        ok &= hook(reinterpret_cast<void*>(game + RR::Methods::Friends::ImportSelected), ImportSelectedFriends,
                   reinterpret_cast<void**>(&importSelectedOriginal));
        ok &= hook(reinterpret_cast<void*>(game + RR::Methods::Friends::ToggleRelationship), ToggleRelationship,
                   reinterpret_cast<void**>(&toggleRelationshipOriginal));
        ok &= hook(reinterpret_cast<void*>(game + RR::Methods::Friends::GestureFriend), GestureFriendRequest,
                   reinterpret_cast<void**>(&gestureFriendOriginal));
        ok &= hook(reinterpret_cast<void*>(game + RR::Methods::Friends::PartyGesture), PartyGesture,
                   reinterpret_cast<void**>(&partyGestureOriginal));
        ok &= hook(reinterpret_cast<void*>(game + RR::Methods::Desktop::Update), DesktopUpdate,
                   reinterpret_cast<void**>(&desktopUpdateOriginal));
        ok &= hook(reinterpret_cast<void*>(game + RR::Methods::Desktop::ReceiveFrame), ReceiveScreenFrame,
                   reinterpret_cast<void**>(&receiveScreenFrameOriginal));
        ok &= hook(reinterpret_cast<void*>(game + RR::Methods::Desktop::SendChunk), SendScreenChunk,
                   reinterpret_cast<void**>(&sendScreenChunkOriginal));
        ok &= hook(reinterpret_cast<void*>(game + RR::Methods::Desktop::SerializeArray), SerializeScreenArray,
                   reinterpret_cast<void**>(&serializeArrayOriginal));
        ok &= hook(reinterpret_cast<void*>(game + RR::Methods::Roomie::HasNoEnergy), RoomieHasNoEnergy,
                   reinterpret_cast<void**>(&roomieHasNoEnergyOriginal));
        ok &= hook(reinterpret_cast<void*>(game + RR::Methods::Roomie::HasNoConversationEnergy), RoomieWheelAccess,
                   reinterpret_cast<void**>(&roomieIsInNoCreditMode));
        ok &= hook(reinterpret_cast<void*>(game + RR::Methods::Roomie::IsAllowedToMove), RoomieHasNoEnergy,
                   reinterpret_cast<void**>(&roomieHasNoEnergyOriginal));
        ok &= hook(reinterpret_cast<void*>(game + RR::Methods::Netcode::SetOffline), SetOffline,
                   reinterpret_cast<void**>(&offlineOriginal));
        ok &= hook(reinterpret_cast<void*>(game + RR::Methods::Tachyon::Ctor), TachyonCtor,
                   reinterpret_cast<void**>(&tachyonCtorOriginal));
        ok &= hook(reinterpret_cast<void*>(game + RR::Methods::Tachyon::SetEncryptionInfo), SetEncryptionInfo,
                   reinterpret_cast<void**>(&setEncryptionInfoOriginal));
        ok &= hook(reinterpret_cast<void*>(game + RR::Methods::Tachyon::Connected), TransportConnected,
                   reinterpret_cast<void**>(&connectedOriginal));
        ok &= hook(reinterpret_cast<void*>(game + RR::Methods::Tachyon::Disconnected), TransportDisconnected,
                   reinterpret_cast<void**>(&disconnectedOriginal));
        ok &= hook(reinterpret_cast<void*>(game + RR::Methods::Tachyon::Failure), TransportFailure,
                   reinterpret_cast<void**>(&transportFailureOriginal));
        ok &= hook(reinterpret_cast<void*>(game + RR::Methods::Punchthrough::Create), Punchthrough,
                   reinterpret_cast<void**>(&punchthroughOriginal));
        ok &= hook(reinterpret_cast<void*>(game + RR::Methods::Exit::FatalQuit), FatalQuit,
                   reinterpret_cast<void**>(&fatalQuitOriginal));
        ok &= hook(reinterpret_cast<void*>(game + RR::Methods::Exit::ModuleScan), ModuleScanDetected,
                   reinterpret_cast<void**>(&fatalQuitOriginal));
        if (suppressDuidMismatch) {
            ok &= hook(reinterpret_cast<void*>(game + RR::Methods::Duid::Check), DuidMismatch,
                       reinterpret_cast<void**>(&duidMismatchOriginal));
        }
        ok &= hook(reinterpret_cast<void*>(game + RR::Methods::Circuits::RemoveFunction), RemoveCircuitFunction,
                   reinterpret_cast<void**>(&removeCircuitFunctionOriginal));
        hookReady = ok;
        Log("[Hooks] late install %s", ok ? "complete" : "partial");
        return ok;
    }
    static bool ResolveApi() {
        if (remoteResolved) {
            return true;
        }
        stringNew = reinterpret_cast<decltype(stringNew)>(Api(RR::Methods::Unity::StringNew));
        objectClass = reinterpret_cast<decltype(objectClass)>(Api(RR::Methods::Unity::ObjectClass));
        objectNew = reinterpret_cast<decltype(objectNew)>(Api(RR::Methods::Unity::ObjectNew));
        byteArrayNew = reinterpret_cast<decltype(byteArrayNew)>(Api(RR::Methods::Unity::ByteArrayNew));
        resolveCaptureType = reinterpret_cast<decltype(resolveCaptureType)>(Api(RR::Methods::Unity::ClassFromName));
        initializeClass = reinterpret_cast<decltype(initializeClass)>(Api(RR::Methods::Unity::ClassInit));
        writeBarrier = reinterpret_cast<decltype(writeBarrier)>(Api(RR::Methods::Unity::WriteBarrier));
        desktopBounds = reinterpret_cast<decltype(desktopBounds)>(Api(RR::Methods::Unity::DesktopBounds));
        uriString = reinterpret_cast<decltype(uriString)>(Api(RR::Methods::Unity::UriString));
        uriCtor = reinterpret_cast<decltype(uriCtor)>(Api(RR::Methods::Unity::UriCtor));
        classMethods = reinterpret_cast<decltype(classMethods)>(Api(RR::Methods::Unity::ClassMethods));
        methodName = reinterpret_cast<decltype(methodName)>(Api(RR::Methods::Unity::MethodName));
        promiseThen = reinterpret_cast<decltype(promiseThen)>(Api(RR::Methods::Unity::PromiseThen));
        promiseError = reinterpret_cast<decltype(promiseError)>(Api(RR::Methods::Unity::PromiseError));
        allPromiseConstructor = reinterpret_cast<decltype(allPromiseConstructor)>(Api(RR::Methods::Unity::AllPromiseCtor));
        importActionConstructor = reinterpret_cast<decltype(importActionConstructor)>(Api(RR::Methods::Unity::ImportActionCtor));
        importErrorActionConstructor = reinterpret_cast<decltype(importErrorActionConstructor)>(Api(RR::Methods::Unity::ImportErrorActionCtor));
        importCleanup = reinterpret_cast<decltype(importCleanup)>(Api(RR::Methods::Unity::ImportCleanup));
        importError = reinterpret_cast<decltype(importError)>(Api(RR::Methods::Unity::ImportError));
        importIsSelected = reinterpret_cast<decltype(importIsSelected)>(Api(RR::Methods::Unity::ImportIsSelected));
        importToggleSelected = reinterpret_cast<decltype(importToggleSelected)>(Api(RR::Methods::Unity::ImportToggleSelected));
        importEventInvoke = reinterpret_cast<decltype(importEventInvoke)>(Api(RR::Methods::Unity::ImportEventInvoke));
        importSelectedOriginal = reinterpret_cast<decltype(importSelectedOriginal)>(Api(RR::Methods::Unity::ImportSelected));
        friendRequestOriginal = reinterpret_cast<decltype(friendRequestOriginal)>(Api(RR::Methods::Unity::FriendRequest));
        sendFriendRequest = reinterpret_cast<decltype(sendFriendRequest)>(Api(RR::Methods::Unity::SendFriendRequest));
        toggleRelationshipOriginal = reinterpret_cast<decltype(toggleRelationshipOriginal)>(Api(RR::Methods::Unity::ToggleRelationship));
        gestureFriendOriginal = reinterpret_cast<decltype(gestureFriendOriginal)>(Api(RR::Methods::Unity::GestureFriend));
        receiveGestureFriend = reinterpret_cast<decltype(receiveGestureFriend)>(Api(RR::Methods::Unity::ReceiveGestureFriend));
        gestureOwnedLocally = reinterpret_cast<decltype(gestureOwnedLocally)>(Api(RR::Methods::Unity::GestureOwnedLocally));
        gestureObjectExists = reinterpret_cast<decltype(gestureObjectExists)>(Api(RR::Methods::Unity::GestureObjectExists));
        gestureHandTransform = reinterpret_cast<decltype(gestureHandTransform)>(Api(RR::Methods::Unity::GestureHandTransform));
        gestureTransformPosition = reinterpret_cast<decltype(gestureTransformPosition)>(Api(RR::Methods::Unity::GestureTransformPosition));
        gestureNetworkPlayer = reinterpret_cast<decltype(gestureNetworkPlayer)>(Api(RR::Methods::Unity::GestureNetworkPlayer));
        partyGestureOriginal = reinterpret_cast<decltype(partyGestureOriginal)>(Api(RR::Methods::Unity::PartyGesture));
        desktopUpdateOriginal = reinterpret_cast<decltype(desktopUpdateOriginal)>(Api(RR::Methods::Unity::DesktopUpdate));
        receiveScreenFrameOriginal = reinterpret_cast<decltype(receiveScreenFrameOriginal)>(Api(RR::Methods::Unity::ReceiveScreenFrame));
        sendScreenChunkOriginal = reinterpret_cast<decltype(sendScreenChunkOriginal)>(Api(RR::Methods::Unity::SendScreenChunk));
        serializeArrayOriginal = reinterpret_cast<decltype(serializeArrayOriginal)>(Api(RR::Methods::Unity::SerializeArray));
        writerReserve = reinterpret_cast<decltype(writerReserve)>(Api(RR::Methods::Unity::WriterReserve));
        roomieHasNoEnergyOriginal = reinterpret_cast<decltype(roomieHasNoEnergyOriginal)>(Api(RR::Methods::Unity::RoomieHasNoEnergy));
        roomieIsInNoCreditMode = reinterpret_cast<decltype(roomieIsInNoCreditMode)>(Api(RR::Methods::Unity::RoomieNoCredit));
        offlineOriginal = reinterpret_cast<decltype(offlineOriginal)>(Api(RR::Methods::Unity::Offline));
        clearTestCasesAndRuns = reinterpret_cast<decltype(clearTestCasesAndRuns)>(Api(RR::Methods::Unity::ClearTests));
        invalidateTestPlans = reinterpret_cast<decltype(invalidateTestPlans)>(Api(RR::Methods::Unity::InvalidateTests));
        tachyonCtorOriginal = reinterpret_cast<decltype(tachyonCtorOriginal)>(Api(RR::Methods::Unity::TachyonCtor));
        setEncryptionInfoOriginal = reinterpret_cast<decltype(setEncryptionInfoOriginal)>(Api(RR::Methods::Unity::SetEncryptionInfo));
        connectedOriginal = reinterpret_cast<decltype(connectedOriginal)>(Api(RR::Methods::Unity::Connected));
        disconnectedOriginal = reinterpret_cast<decltype(disconnectedOriginal)>(Api(RR::Methods::Unity::Disconnected));
        transportFailureOriginal = reinterpret_cast<decltype(transportFailureOriginal)>(Api(RR::Methods::Unity::Failure));
        punchthroughOriginal = reinterpret_cast<decltype(punchthroughOriginal)>(Api(RR::Methods::Unity::Punchthrough));
        fatalQuitOriginal = reinterpret_cast<decltype(fatalQuitOriginal)>(Api(RR::Methods::Unity::FatalQuit));
        duidMismatchOriginal = reinterpret_cast<decltype(duidMismatchOriginal)>(Api(RR::Methods::Unity::DuidMismatch));
        removeCircuitFunctionOriginal = reinterpret_cast<decltype(removeCircuitFunctionOriginal)>(Api(RR::Methods::Unity::RemoveFunction));
        sendOriginal = reinterpret_cast<decltype(sendOriginal)>(Api(RR::Methods::Unity::SendRequest));
        callbackOriginal = reinterpret_cast<decltype(callbackOriginal)>(Api(RR::Methods::Unity::CallCallback));
        certificateOriginal = reinterpret_cast<decltype(certificateOriginal)>(Api(RR::Methods::Unity::Certificate));
        roomieUriCtorOriginal = reinterpret_cast<decltype(roomieUriCtorOriginal)>(Api(RR::Methods::Unity::RoomieUriCtor));
        responseBody = reinterpret_cast<void*>(static_cast<uintptr_t>(RR::Offsets::BestHttpResponse::Data));
        responseStatus = reinterpret_cast<void*>(static_cast<uintptr_t>(RR::Offsets::BestHttpResponse::Status));
        responseString = reinterpret_cast<void*>(static_cast<uintptr_t>(RR::Offsets::BestHttpResponse::Data));
        remoteResolved = stringNew && objectClass && objectNew && byteArrayNew && resolveCaptureType &&
                         initializeClass && writeBarrier && desktopBounds && uriString && uriCtor &&
                         sendOriginal && callbackOriginal && certificateOriginal;
        return remoteResolved;
    }
    static DWORD WINAPI Start(LPVOID) {
        startupTick = GetTickCount64();
        AddVectoredExceptionHandler(1, NativeFault);
        game = reinterpret_cast<uintptr_t>(GetModuleHandleW(L"GameAssembly.dll"));
        unity = reinterpret_cast<uintptr_t>(GetModuleHandleW(L"UnityPlayer.dll"));
        if (!game || !unity) {
            return 0;
        }
        networkConfig = RR::Config::LoadNetwork();
        suppressDuidMismatch = RR::Config::SuppressDuidMismatch();
        heartbeatMinIntervalSeconds = RR::Config::HeartbeatInterval();
        screenShareFps = RR::Config::ScreenShareFps();
        tachyonPublicKey = RR::Config::TachyonPublicKey();
        // API exports may not be populated during DLL_PROCESS_ATTACH. Wait with a
        // bounded deadline and retry rather than dereferencing null pointers.
        const ULONGLONG deadline = startupTick + 120000;
        while (GetTickCount64() < deadline) {
            if (ResolveApi() && InstallLateHooks()) {
                Log("[Startup] native hooks ready");
                break;
            }
            Sleep(100);
        }
        return 0;
    }
    static void Initialize() {
        if (installRequested) {
            return;
        }
        installRequested = true;
        CreateThread(nullptr, 0, Start, nullptr, 0, nullptr);
    }
    void Install() {
        Initialize();
    }
    void Shutdown() {
        if (captureGdiToken) {
            Gdiplus::GdiplusShutdown(captureGdiToken);
            captureGdiToken = 0;
        }
    }
} // namespace RR::Patches
