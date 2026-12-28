#include "PatchesBase.inc"

    // ---- Request-budget cuts (port of plugin RequestBudgetPatch, 4b948d6) ----
    // The 2026 client has no BepInEx plugin, so the same cuts live here at
    // the BestHTTP SendRequest/CallCallback hooks:
    //  1. Presence heartbeat: the client POSTs /player/heartbeat every
    //     ~15-30s; the server only echoes stored presence (TTL 900s), so
    //     beats inside HeartbeatMinIntervalSeconds (default 120) are
    //     answered locally by replaying the last real response object.
    //     Unlike the plugin we cannot read auth/body here (no verified
    //     offsets), so a presence change can lag up to the interval.
    //  2. Static bootstrap GETs (nameserver doc, /api/config/*,
    //     gameconfigs, islanded versions, voice config) replayed within
    //     the workers' own Cache-Control TTLs. Version-check and
    //     per-account routes are never cached.
    //  3. img/cdn images replayed from a session cache (the plugin's
    //     disk cache cannot be reproduced without verified HTTPResponse
    //     construction offsets; reusing the real response object avoids
    //     fabricating one).
    // Generic in-flight GET dedupe and the client-command poll are
    // plugin-only (2026 has no command poll; method type has no verified
    // offset here). Everything fails open: any doubt forwards the
    // original request untouched. A cached response pointer is only
    // replayed after revalidating its class, status and exact body
    // bytes against the copy taken at capture, so a collected/reused
    // object is detected and the request goes to the network instead.
    struct BudgetEntry {
        void* response = nullptr;
        void* klass = nullptr;
        std::vector<char> body;
        ULONGLONG tick = 0;
        int ttlSeconds = 0;
        ULONGLONG lastStaleReplay = 0;
    };
    // v1.1.95 Lane B: bounded in-flight dedupe for short-TTL Watch reads.
    // Unlike the v1.1.93 coalescing removed in v1.1.94, waiters are never
    // held indefinitely: a watchdog releases every waiter to the network
    // after 3.5 s if the leader has not called back (cancelled/collected
    // leader), and at most 4 waiters queue per URL.
    struct BudgetInflight {
        ULONGLONG leaderTick = 0;
        std::vector<void*> waiters;
    };
    static std::map<std::string, BudgetInflight> budgetInflight;
    static std::atomic<bool> budgetWatchdogStarted{false};
    static std::mutex budgetLock;
    static std::map<std::string, BudgetEntry> budgetCache;
    static std::map<void*, ULONGLONG> requestStart;
    static size_t budgetBytes = 0;
    static long budgetReplayed = 0;
    // v1.1.94: set after a successful write. For a short window, reads on the
    // same service add `Cache-Control: no-cache` so the worker edge cache cannot
    // answer with the pre-action copy (the UI looked out of sync after toggles).
    static std::atomic<ULONGLONG> budgetFreshUntil{0};

    // ---- Mid-session failover ----
    // Launch routing only picks the primary domain once; if it starts
    // failing mid-session (quota/block), nothing rerouted and the session
    // died. Count consecutive transport/server failures on service-domain
    // candidates (Network::IsFailoverCandidate: img/cdn/ai excluded) and
    // latch process-wide once at least 3 failures span at least 2 distinct
    // service labels, so one worker's 5xx (e.g. an econ queue 503) cannot
    // split-brain the session while a domain-wide outage still latches.
    // A status below 400 proves the domain answered and resets the streak;
    // 4xx neither counts nor resets. The failed request itself is never
    // replayed: the client's next action/retry is the first failover
    // request, including a future /connect/token mint and ns.rec.net
    // re-discovery. BudgetReplay calls callbackOriginal directly, so local
    // replays never reach Callback and cannot reset the streak. An already
    // open SignalR hub socket is not BestHTTP and stays on the primary
    // domain until the client reconnects; its next negotiate is HTTP and
    // moves. Live push may therefore lag until reconnect/relaunch.
    static std::mutex failoverLock;
    static int cfFailStreak = 0;
    static std::set<std::string> cfFailLabels;
    static std::atomic<bool> failedOver{false};
    static void ObserveFailover(const std::string& url, int status) {
        if (failedOver.load(std::memory_order_relaxed) || !networkConfig.IsFailoverCandidate(url)) {
            return;
        }
        bool latched = false;
        {
            std::lock_guard<std::mutex> guard(failoverLock);
            if (failedOver.load(std::memory_order_relaxed)) {
                return;
            }
            if (status == -1 || status == 0 || status >= 500) {
                ++cfFailStreak;
                RR::Config::Url parsed;
                if (RR::Config::ParseUrl(url, parsed)) {
                    cfFailLabels.insert(RR::Config::Network::FirstLabel(parsed.host));
                }
                if (cfFailStreak >= 3 && cfFailLabels.size() >= 2) {
                    failedOver.store(true, std::memory_order_release);
                    latched = true;
                }
            } else if (status > 0 && status < 400) {
                cfFailStreak = 0;
                cfFailLabels.clear();
            }
        }
        if (latched) {
            Log("[FAILOVER] Cloudflare failing mid-session; future requests -> CMO %s (failed requests not "
                "replayed)",
                networkConfig.failoverHost.c_str());
        }
    }

    static std::string BudgetPath(const std::string& url, RR::Config::Url& parsed) {
        if (!RR::Config::ParseUrl(url, parsed)) {
            return std::string();
        }
        std::string path = url.substr(parsed.authorityEnd);
        const auto cut = path.find_first_of("?#");
        if (cut != std::string::npos) {
            path.resize(cut);
        }
        return path;
    }
    static std::string FirstLabel(const std::string& host) {
        const auto dot = host.find('.');
        return dot == std::string::npos ? host : host.substr(0, dot);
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
    // TTL seconds when this URL is budget-cacheable, else 0.
    static int BudgetTtl(const std::string& url) {
        RR::Config::Url parsed;
        const std::string path = BudgetPath(url, parsed);
        if (parsed.host.empty()) {
            return 0;
        }
        const std::string lower = RR::Config::Lower(path);
        if (lower.size() >= 17 &&
            lower.compare(lower.size() - 17, 17, "/player/heartbeat") == 0) {
            return heartbeatMinIntervalSeconds;
        }
        if (lower.rfind("/api/config/", 0) == 0) {
            return 3600;
        }
        if (lower == "/api/gameconfigs/v1/all" ||
            lower == "/api/versioncheck/islandedversions") {
            return 1800;
        }
        if (lower == "/voice/config") {
            return 3600;
        }
        if ((path == "/" || path.empty()) && FirstLabel(parsed.host) == "ns") {
            return 1800;
        }
        const std::string label = FirstLabel(parsed.host);
        if (label == "img" || label == "cdn") {
            return 7 * 24 * 3600;
        }
        // Watch / Play list reads: replay only known GET routes. In particular,
        // /rooms/bulk also accepts POST and must always reach the server.
        if (label == "rooms") {
            static const char* const kReadOnlyRooms[] = {
                "/rooms/hot",
                "/rooms/base",
                "/rooms/search",
                "/rooms/recommendations",
                "/rooms/curated_playlists",
                "/rooms/carousel/",
                "/rooms/visitedby/",
                "/rooms/favoritedby/",
                "/rooms/ownedby/",
                "/rooms/createdby/",
                "/rooms/contributedby/",
            };
            for (const char* prefix : kReadOnlyRooms) {
                if (lower.rfind(prefix, 0) == 0) {
                    return 60;
                }
            }
        }
        if (label == "lists") {
            if (lower.rfind("/algorithmiclists/", 0) == 0 ||
                lower.rfind("/curatedlists/bulk", 0) == 0) {
                return 60;
            }
        }
        // Profile / people-search / social reads (accounts worker). Every route
        // below is GET-only (account writes live under /account/me/...), so a
        // 200 body can be replayed for a few seconds: Watch profiles, people
        // search and stats then open without waiting on a round trip.
        if (label == "accounts") {
            static const char* const kReadOnlyAccounts[] = {
                "/account/search", "/emojiConfig/whitelistedEmojis", "/fluxsocial/stats",
                "/fluxsocial/rooms", "/fluxsocial/photos", "/fluxsocial/me",
                "/fluxsocial/status", "/fluxsocial/creators/public",
                "/fluxsocial/profile/public/", "/fluxsocial/tokens/public/",
            };
            for (const char* prefix : kReadOnlyAccounts) {
                if (lower.rfind(prefix, 0) == 0) {
                    return 60;
                }
            }
            if (lower.rfind("/account/bulk", 0) == 0 && url.find('?') != std::string::npos) {
                return 60;
            }
            if (lower.rfind("/account/", 0) == 0) {
                size_t pos = 9;
                while (pos < lower.size() && lower[pos] >= '0' && lower[pos] <= '9') {
                    ++pos;
                }
                if (pos > 9) {
                    const std::string rest = lower.substr(pos);
                    if (rest.empty() || rest == "/bio") {
                        return 60;
                    }
                }
            }
        }
        return 0;
    }
    static bool BudgetBody(void* response, std::vector<char>& body) {
        if (!response) {
            return false;
        }
        const auto address = reinterpret_cast<uintptr_t>(response);
        auto data = *reinterpret_cast<void**>(address + RR::Offsets::HTTPResponse::Data);
        if (!data) {
            return false;
        }
        const int length = *reinterpret_cast<int*>(
            reinterpret_cast<uintptr_t>(data) + RR::Offsets::ManagedArray::Length);
        if (length <= 0 || length > 4 * 1024 * 1024) {
            return false;
        }
        const auto bytes = reinterpret_cast<const char*>(
            reinterpret_cast<uintptr_t>(data) + RR::Offsets::ManagedArray::Data);
        body.assign(bytes, bytes + length);
        return true;
    }
    static void BudgetCapture(const std::string& url, void* response, int status) {
        const int ttl = BudgetTtl(url);
        if (!ttl || status != 200 || !response) {
            return;
        }
        std::vector<char> body;
        if (!BudgetBody(response, body)) {
            return;
        }
        std::lock_guard<std::mutex> guard(budgetLock);
        auto existing = budgetCache.find(url);
        if (existing != budgetCache.end()) {
            budgetBytes -= existing->second.body.size();
            budgetCache.erase(existing);
        }
        // Session caps: 256 entries / 64 MiB of body copies, oldest out.
        while (budgetCache.size() >= 256 || budgetBytes + body.size() > 64u * 1024 * 1024) {
            auto oldest = budgetCache.begin();
            for (auto it = budgetCache.begin(); it != budgetCache.end(); ++it) {
                if (it->second.tick < oldest->second.tick) {
                    oldest = it;
                }
            }
            if (oldest == budgetCache.end()) {
                break;
            }
            budgetBytes -= oldest->second.body.size();
            budgetCache.erase(oldest);
        }
        BudgetEntry entry;
        entry.response = response;
        entry.klass = objectClass(response);
        entry.body = std::move(body);
        entry.tick = GetTickCount64();
        entry.ttlSeconds = ttl;
        budgetBytes += entry.body.size();
        budgetCache.emplace(url, std::move(entry));
    }
    // True when the request was answered locally (skip the network).
    static bool BudgetReplay(void* request, const std::string& url) {
        if (!BudgetTtl(url) || !callbackOriginal) {
            return false;
        }
        void* response = nullptr;
        {
            std::lock_guard<std::mutex> guard(budgetLock);
            auto found = budgetCache.find(url);
            if (found == budgetCache.end()) {
                return false;
            }
            BudgetEntry& entry = found->second;
            const ULONGLONG now = GetTickCount64();
            const ULONGLONG age = now - entry.tick;
            const bool fresh = age < static_cast<ULONGLONG>(entry.ttlSeconds) * 1000;
            // v1.1.95 stale grace: short-TTL Watch feeds replay up to 180 s
            // old, at most once per 30 s per URL (next open refreshes), so a
            // reopen just past the TTL paints instantly instead of paying a
            // full round trip. Never stale after a write: mutations drop
            // short-TTL entries and the post-write fresh window blocks this.
            const bool staleGrace = !fresh && entry.ttlSeconds <= 60 && age < 180000 &&
                                    now - entry.lastStaleReplay >= 30000 &&
                                    now >= budgetFreshUntil.load(std::memory_order_relaxed);
            if (!fresh && !staleGrace) {
                return false;
            }
            if (staleGrace) {
                entry.lastStaleReplay = now;
            }
            // Revalidate the retained object before trusting the pointer.
            if (!entry.response || objectClass(entry.response) != entry.klass ||
                *reinterpret_cast<int*>(reinterpret_cast<uintptr_t>(entry.response) +
                                        RR::Offsets::HTTPResponse::StatusCode) != 200) {
                budgetBytes -= entry.body.size();
                budgetCache.erase(found);
                return false;
            }
            std::vector<char> body;
            if (!BudgetBody(entry.response, body) || body != entry.body) {
                budgetBytes -= entry.body.size();
                budgetCache.erase(found);
                return false;
            }
            response = entry.response;
            if (++budgetReplayed == 1 || budgetReplayed % 100 == 0) {
                Log("[Budget] replayed %ld requests locally this session", budgetReplayed);
            }
        }
        auto field = reinterpret_cast<void**>(reinterpret_cast<uintptr_t>(request) +
                                              RR::Offsets::HTTPRequest::Response);
        *field = response;
        writeBarrier(field, response);
        callbackOriginal(request, nullptr);
        return true;
    }
    // v1.1.94: URL heuristics for successful writes (this build has no verified
    // HTTP method offset). Only the hosts whose short-TTL reads are cached can
    // leave a stale UI; routes already known as cached reads never match.
    static bool BudgetMutation(const std::string& url) {
        RR::Config::Url parsed;
        const std::string path = RR::Config::Lower(BudgetPath(url, parsed));
        if (path.empty() || BudgetTtl(url) > 0) {
            return false;
        }
        const std::string label = FirstLabel(parsed.host);
        if (label == "rooms") {
            if (path == "/rooms") {
                return true;
            }
            static const char* const kHints[] = {
                "/interactionby/me/cheer", "/interactionby/me/favorite", "/modify",
                "/publish_save", "/permissions", "/accessibility", "/description",
                "/roles", "/clone", "/report", "/visit", "/delete", "/data", "/saves",
            };
            for (const char* hint : kHints) {
                if (path.find(hint) != std::string::npos) {
                    return true;
                }
            }
        } else if (label == "accounts") {
            return path.rfind("/account/me/", 0) == 0 || path == "/account/create";
        } else if (label == "lists") {
            return path.find("/createlistifneeded") != std::string::npos ||
                   path == "/contextualfeatures";
        }
        return false;
    }
    static void BudgetDropShort(const std::string& label) {
        std::lock_guard<std::mutex> guard(budgetLock);
        size_t dropped = 0;
        for (auto it = budgetCache.begin(); it != budgetCache.end();) {
            if (it->second.ttlSeconds <= 60) {
                budgetBytes -= it->second.body.size();
                it = budgetCache.erase(it);
                ++dropped;
            } else {
                ++it;
            }
        }
        if (dropped) {
            Log("[Budget] write on %s dropped %zu cached reads", label.c_str(), dropped);
        }
    }
    // Tell the worker edge cache to rebuild the next read after a write, so it
    // cannot answer with the pre-action public copy.
    static void BudgetSetHeader(void* request, const char* name, const char* value) {
        static void* setHeader = nullptr;
        static bool tried = false;
        if (!tried) {
            tried = true;
            setHeader = Themes::Method(objectClass(request), "SetHeader", 2);
            Log("[Budget] SetHeader method=%d", !!setHeader);
        }
        if (!setHeader) {
            return;
        }
        bool ok = false;
        Themes::Call(setHeader, request, {Themes::Str(name), Themes::Str(value)}, &ok);
    }
    static void BudgetNoCache(void* request, const std::string& label) {
        if (!request || GetTickCount64() >= budgetFreshUntil.load(std::memory_order_relaxed)) {
            return;
        }
        if (label != "rooms" && label != "accounts" && label != "lists") {
            return;
        }
        BudgetSetHeader(request, "Cache-Control", "no-cache");
    }
    // v1.1.95 gzip: the client sent identity encoding, paying 42 KB for
    // rooms/hot, 183 KB gameconfigs, 77 KB avatar search instead of the
    // 3.6/36/13 KB gzip bodies the workers already serve. BestHTTP
    // decompresses Content-Encoding: gzip natively; ask for it on the
    // JSON service labels only (never img/cdn binaries).
    static void BudgetGzip(void* request, const std::string& label) {
        if (!request) {
            return;
        }
        if (label != "rooms" && label != "accounts" && label != "lists" && label != "api" &&
            label != "econ" && label != "clubs" && label != "playersettings" && label != "match") {
            return;
        }
        BudgetSetHeader(request, "Accept-Encoding", "gzip");
    }
    // Watchdog: release dedupe waiters whose leader never called back.
    static DWORD WINAPI BudgetWatchdog(void*) {
        for (;;) {
            Sleep(250);
            std::vector<void*> release;
            {
                std::lock_guard<std::mutex> guard(budgetLock);
                const ULONGLONG now = GetTickCount64();
                for (auto it = budgetInflight.begin(); it != budgetInflight.end();) {
                    if (now - it->second.leaderTick >= 3500) {
                        release.insert(release.end(), it->second.waiters.begin(),
                                       it->second.waiters.end());
                        it = budgetInflight.erase(it);
                    } else {
                        ++it;
                    }
                }
            }
            for (void* waiter : release) {
                if (sendOriginal) {
                    sendOriginal(waiter, nullptr);
                }
            }
            if (!release.empty()) {
                Log("[Budget] dedupe watchdog released %zu waiters", release.size());
            }
        }
    }
    // True when this duplicate was held as a waiter (skip the network for
    // now; Callback answers it, or the watchdog releases it in 3.5 s).
    static bool BudgetDedupe(void* request, const std::string& url, bool latched,
                             bool failoverCandidate) {
        if (latched && failoverCandidate) {
            return false;
        }
        const int ttl = BudgetTtl(url);
        if (ttl <= 0 || ttl > 60) {
            return false;
        }
        std::lock_guard<std::mutex> guard(budgetLock);
        auto found = budgetInflight.find(url);
        if (found == budgetInflight.end()) {
            BudgetInflight entry;
            entry.leaderTick = GetTickCount64();
            budgetInflight.emplace(url, std::move(entry));
            if (!budgetWatchdogStarted.exchange(true)) {
                HANDLE thread = CreateThread(nullptr, 0, BudgetWatchdog, nullptr, 0, nullptr);
                if (thread) {
                    CloseHandle(thread);
                }
            }
            return false;
        }
        if (found->second.waiters.size() >= 4) {
            return false;
        }
        found->second.waiters.push_back(request);
        return true;
    }
    static void* Send(void* request, void* method) {
        // First RecNet request runs on the main thread after IL2CPP init: set up themes once.
        // Themes scrapped (owner, 2026-12-08): their Graphic/TMP/Button/Canvas hooks stay off so
        // they cannot recolour or swallow game UI such as the Maker Pen palette.
        // Themes::Start();
        QuitFix::Start();
        TextFix::Start();
        // Radio (Update 50): default OFF. Start() only reads
        // FLUXREC_ENABLE_RADIO / FLUXREC_DISABLE_RADIO / radio.txt; if
        // enabled it chains into Ultra's pump and installs its own
        // Button.Press click hook. No resolution, card, or stream work
        // happens here or on the loading path when disabled.
        Themes::Radio::Start();
        // Preserve the client's Uri type and constructor semantics. Replacing
        // the managed reference also requires IL2CPP's write barrier; a raw field
        // store alone can make the new object invisible to the collector.
        // C++ catch contains C++ failures here, not access violations under /EHsc.
        try {
            auto field = reinterpret_cast<void**>(reinterpret_cast<uintptr_t>(request) +
                                                  RR::Offsets::HTTPRequest::Uri);
            if (request && *field) {
                std::string url;
                if (StringUtf8(uriString(*field, nullptr), url)) {
                    TextFix::OnHttpRequest(url.c_str());
                    // Snapshot the latch and candidacy before rewriting: a
                    // concurrent latch must not split this request between
                    // the primary rewrite and the failover budget rule, and
                    // the rewritten failover URL is no longer a candidate.
                    const bool latched = failedOver.load(std::memory_order_acquire);
                    const bool failoverCandidate = networkConfig.IsFailoverCandidate(url);
                    const bool rewritten = networkConfig.Rewrite(url, latched);
                    if (rewritten) {
                        void* value = stringNew(url.c_str());
                        void* replacement = objectNew(objectClass(*field));
                        if (value && replacement) {
                            uriCtor(replacement, value, nullptr);
                            *field = replacement;
                            writeBarrier(field, replacement);
                            LogVerbose("[HTTP] redirected configured endpoint");
                        }
                    }
                    // Paths, queries and headers may contain account data.
                    RR::Config::Url parsed;
                    if (RR::Config::ParseUrl(url, parsed)) {
                        LogVerbose("[HTTP] host=%s", parsed.host.c_str());
                    }
                    Themes::DevOnly::Capture(request, url);
                    // Once latched, never answer a service candidate from
                    // the primary-domain cache: a heartbeat replay would
                    // mask presence on the failover host and a static
                    // replay would serve a discovery doc naming primary
                    // hosts. The request goes to the failover host instead.
                    if (!(latched && failoverCandidate) && BudgetReplay(request, url)) {
                        return request;
                    }
                    {
                        const std::string timingLabel = FirstLabel(parsed.host);
                        const bool timed = timingLabel == "rooms" || timingLabel == "lists" ||
                                           timingLabel == "accounts" || timingLabel == "match" ||
                                           timingLabel == "api" || timingLabel == "playersettings" ||
                                           timingLabel == "clubs" || timingLabel == "econ";
                        if (timed) {
                            std::lock_guard<std::mutex> guard(budgetLock);
                            if (requestStart.size() < 1024) {
                                requestStart[request] = GetTickCount64();
                            }
                        }
                        BudgetGzip(request, timingLabel);
                        BudgetNoCache(request, timingLabel);
                        if (BudgetDedupe(request, url, latched, failoverCandidate)) {
                            return request;
                        }
                    }
                }
            }
        } catch (...) {
            LogVerbose("[HTTP] rewrite failed; request forwarded");
        }
        return sendOriginal(request, method);
    }
    // TargetUri +0x20 is verified by the runtime field capture. Keep the client's
    // original certificate policy for hosts outside the configured service domain.
    static void Certificate(void* instance, void* certificate, void* method) {
        try {
            void* uri = *reinterpret_cast<void**>(reinterpret_cast<uintptr_t>(instance) +
                                                  RR::Offsets::TlsAuthentication::TargetUri);
            std::string url;
            if (uri && StringUtf8(uriString(uri, nullptr), url) && networkConfig.disableCertificatePinning &&
                networkConfig.Owns(url)) {
                return;
            }
        } catch (...) {
            Log("[TLS] target unreadable; original policy retained");
        }
        certificateOriginal(instance, certificate, method);
    }
    static void Callback(void* request, void* method) {
        try {
            auto address = reinterpret_cast<uintptr_t>(request);
            if (!request) {
                callbackOriginal(request, method);
                return;
            }
            auto response = *reinterpret_cast<uintptr_t*>(address + RR::Offsets::HTTPRequest::Response);
            auto uri = *reinterpret_cast<void**>(address + RR::Offsets::HTTPRequest::Uri);
            std::string url;
            if (uri && StringUtf8(uriString(uri, nullptr), url)) {
                const int status =
                    response ? *reinterpret_cast<int*>(response + RR::Offsets::HTTPResponse::StatusCode) : -1;
                LogVerbose("[Response] status=%d", status);
                const ULONGLONG now = GetTickCount64();
                ULONGLONG started = 0;
                {
                    std::lock_guard<std::mutex> guard(budgetLock);
                    auto timing = requestStart.find(request);
                    if (timing != requestStart.end()) {
                        started = timing->second;
                        requestStart.erase(timing);
                    }
                }
                RR::Config::Url timingUrl;
                const std::string label =
                    RR::Config::ParseUrl(url, timingUrl) ? FirstLabel(timingUrl.host) : std::string("?");
                const ULONGLONG duration = started ? now - started : 0;
                if (started && (duration >= 800 || verboseLogging)) {
                    Log("[Timing] %s status=%d ms=%llu", label.c_str(), status, duration);
                }
                ObserveFailover(url, status);
                // v1.1.94: a Cloudflare route that hangs and eventually answers
                // 200 never tripped the failover latch; count slow answers as a
                // failure so the session moves to CMO instead of stalling UI.
                if (started && duration >= 6000 && status > 0 && status < 400) {
                    ObserveFailover(url, 503);
                }
                BudgetCapture(url, reinterpret_cast<void*>(response), status);
                {
                    std::vector<void*> waiters;
                    {
                        std::lock_guard<std::mutex> guard(budgetLock);
                        auto held = budgetInflight.find(url);
                        if (held != budgetInflight.end()) {
                            waiters = std::move(held->second.waiters);
                            budgetInflight.erase(held);
                        }
                    }
                    for (void* waiter : waiters) {
                        if (response && callbackOriginal) {
                            auto field = reinterpret_cast<void**>(
                                reinterpret_cast<uintptr_t>(waiter) +
                                RR::Offsets::HTTPRequest::Response);
                            *field = reinterpret_cast<void*>(response);
                            writeBarrier(field, reinterpret_cast<void*>(response));
                            callbackOriginal(waiter, nullptr);
                        } else if (sendOriginal) {
                            sendOriginal(waiter, nullptr);
                        }
                    }
                    if (!waiters.empty()) {
                        Log("[Budget] dedupe answered %zu waiters", waiters.size());
                    }
                }
                if (status >= 200 && status < 300 && BudgetMutation(url)) {
                    budgetFreshUntil.store(now + 10000, std::memory_order_relaxed);
                    BudgetDropShort(label);
                }
                // Endpoint inventory: log each distinct (status, host+path) once, with
                // digits masked and the query dropped, so missing/failing RecNet calls
                // can be diffed against the server routes without leaking account data.
                {
                    static std::mutex seenLock;
                    static std::map<std::string, bool> seen;
                    std::string key = url.substr(0, url.find('?'));
                    const auto scheme = key.find("://");
                    if (scheme != std::string::npos) {
                        key = key.substr(scheme + 3);
                    }
                    for (auto& ch : key) {
                        if (ch >= '0' && ch <= '9') {
                            ch = '#';
                        }
                    }
                    key = std::to_string(status) + " " + key;
                    std::lock_guard<std::mutex> guard(seenLock);
                    if (seen.size() < 2000 && seen.emplace(key, true).second) {
                        Log("[Endpoint] %s", key.c_str());
                    }
                }
                // 20260323.14 caches case detail and run category lists separately.
                // Successful writes previously invalidated only the detail, leaving
                // the run's old TestCases until the whole menu was reopened. Clear
                // both native caches before delivering the completion to the UI.
                const std::string path = url.substr(0, url.find_first_of("?#"));
                RR::Config::Url parsed;
                const bool configured = RR::Config::ParseUrl(path, parsed) && networkConfig.Owns(path);
                const std::string route = configured ? path.substr(parsed.authorityEnd) : std::string();
                const std::string casePrefix = "/api/testcasemanagement/v1/testcase/";
                const auto action = path.substr(path.find_last_of('/') + 1);
                if (status >= 200 && status < 300 && configured &&
                    route.compare(0, casePrefix.size(), casePrefix) == 0 &&
                    (action == "claim" || action == "unclaim" || action == "status" || action == "comment") &&
                    clearTestCasesAndRuns && invalidateTestPlans) {
                    clearTestCasesAndRuns(nullptr);
                    invalidateTestPlans(nullptr);
                    LogVerbose("[TCM] successful %s invalidated case, run and plan caches", action.c_str());
                }
            }
        } catch (...) {
            Log("[Response] diagnostic unavailable");
        }
        callbackOriginal(request, method);
    }
    // RecNet.Images.BNYRIKRSADD(byte[], byte[]) is the build's private RSA verifier.
    // Optional compatibility mode for images not signed by the retired service.
    static bool ImageVerify(void* data, void*, void*) {
        return data != nullptr;
    }
    static bool Hook(uintptr_t rva, void* callback, void** original, const char* name) {
        // Create and queue only; callbacks must not run while their dependencies
        // are still being resolved. Initialize applies the queue at the end.
        // Failure before application removes created hooks via MH_Uninitialize.
        auto target = reinterpret_cast<void*>(game + rva);
        auto result = MH_CreateHook(target, callback, original);
        if (result == MH_OK) {
            result = MH_QueueEnableHook(target);
        }
        if (result != MH_OK) {
            Log("[Hook] %s failed status=%d", name, result);
        } else {
            LogVerbose("[Hook] %s rva=%llX status=%d", name, rva, result);
        }
        return result == MH_OK;
    }
    DWORD Initialize(const RR::Config::Settings& settings) {
        // main.cpp has validated this snapshot and the loaded fingerprints. Copy
        // configuration before resolving or enabling callbacks; initialization
        // is once per process, with no concurrent settings reload or live unload.
        networkConfig = settings.network;
        tachyonPublicKey = settings.voiceKeyXml;
        screenShareFps = settings.framesPerSecond;
        suppressDuidMismatch = settings.suppressDuidMismatch;
        heartbeatMinIntervalSeconds = settings.heartbeatMinIntervalSeconds;
        game = reinterpret_cast<uintptr_t>(GetModuleHandleW(L"GameAssembly.dll"));
        unity = reinterpret_cast<uintptr_t>(GetModuleHandleW(L"UnityPlayer.dll"));
        if (!game || !unity) {
            return 2;
        }
        if (verboseLogging) {
            AddVectoredExceptionHandler(1, NativeFault);
        }
        // Injection can arrive during IL2CPP startup. Wait at most five seconds
        // for the known string allocator slot, then validate each API separately.
        // This native worker is not an attached managed thread: do not initialize
        // capture metadata or allocate managed capture objects here.
        auto table = reinterpret_cast<uintptr_t*>(unity + RR::Methods::Unity::ApiTable);
        auto deadline = GetTickCount64() + 5000;
        while ((table[176] < game || table[176] >= game + RR::Methods::GameAssembly::ImageSize) &&
               GetTickCount64() < deadline) {
            Sleep(1);
        }
        stringNew = reinterpret_cast<decltype(stringNew)>(Api(176));
        objectClass = reinterpret_cast<decltype(objectClass)>(Api(132));
        objectNew = reinterpret_cast<decltype(objectNew)>(Api(135));
        writeBarrier = reinterpret_cast<decltype(writeBarrier)>(
            Gate(reinterpret_cast<void*>(game + RR::Methods::Il2Cpp::WriteBarrier)));
        uriString = reinterpret_cast<decltype(uriString)>(
            Gate(reinterpret_cast<void*>(game + RR::Methods::Uri::ToString)));
        uriCtor = reinterpret_cast<decltype(uriCtor)>(
            Gate(reinterpret_cast<void*>(game + RR::Methods::Uri::Constructor)));
        // Runtime schema and disassembly: XLTUBXECNWL.Clear clears both
        // case/run dictionaries; TIDOPNTGJQL expires the plan-list timestamp.
        clearTestCasesAndRuns = reinterpret_cast<decltype(clearTestCasesAndRuns)>(
            Gate(reinterpret_cast<void*>(game + RR::Methods::TestCases::ClearCasesAndRuns)));
        invalidateTestPlans = reinterpret_cast<decltype(invalidateTestPlans)>(
            Gate(reinterpret_cast<void*>(game + RR::Methods::TestCases::InvalidatePlans)));
        if (!writeBarrier || !stringNew || !objectClass || !objectNew || !uriString || !uriCtor ||
            !clearTestCasesAndRuns || !invalidateTestPlans) {
            Log("[Build] API gates unavailable");
            return 3;
        }
        if (MH_Initialize() != MH_OK) {
            return 4;
        }
        // Fresh live schema: HFPKPTLHCFN.PLWVBUBSAGX(int display,int width,int quality)
        // returns JPEG byte[]. LRXOTPJJTEJ returns plain Rectangle(x,y,w,h).
        // MemoryStream.ToArray at 8A8CF70 verifies Byte[] type slot FCCC8F0,
        // metadata resolver C400D0 and array allocator C3F460 on this fingerprint.
        desktopBounds = reinterpret_cast<decltype(desktopBounds)>(
            Gate(reinterpret_cast<void*>(game + RR::Methods::DesktopCapture::Bounds)));
        byteArrayNew = reinterpret_cast<decltype(byteArrayNew)>(
            Gate(reinterpret_cast<void*>(game + RR::Methods::Il2Cpp::ByteArrayNew)));
        resolveCaptureType = reinterpret_cast<decltype(resolveCaptureType)>(
            Gate(reinterpret_cast<void*>(game + RR::Methods::Il2Cpp::ResolveType)));
        initializeClass = reinterpret_cast<decltype(initializeClass)>(
            Gate(reinterpret_cast<void*>(game + RR::Methods::Il2Cpp::InitializeClass)));
        sendFriendRequest = reinterpret_cast<decltype(sendFriendRequest)>(
            Gate(reinterpret_cast<void*>(game + RR::Methods::Friends::SendRequest)));
        receiveGestureFriend = reinterpret_cast<decltype(receiveGestureFriend)>(
            Gate(reinterpret_cast<void*>(game + RR::Methods::Friends::ReceiveGestureRequest)));
        gestureOwnedLocally = reinterpret_cast<decltype(gestureOwnedLocally)>(
            Gate(reinterpret_cast<void*>(game + RR::Methods::Friends::OwnedLocally)));
        gestureObjectExists = reinterpret_cast<decltype(gestureObjectExists)>(
            Gate(reinterpret_cast<void*>(game + RR::Methods::Friends::ObjectExists)));
        gestureHandTransform = reinterpret_cast<decltype(gestureHandTransform)>(
            Gate(reinterpret_cast<void*>(game + RR::Methods::Friends::HandTransform)));
        gestureTransformPosition = reinterpret_cast<decltype(gestureTransformPosition)>(
            Gate(reinterpret_cast<void*>(game + RR::Methods::Friends::TransformPosition)));
        gestureNetworkPlayer = reinterpret_cast<decltype(gestureNetworkPlayer)>(
            Gate(reinterpret_cast<void*>(game + RR::Methods::Friends::NetworkPlayer)));
        classMethods = reinterpret_cast<decltype(classMethods)>(Api(124));
        methodName = reinterpret_cast<decltype(methodName)>(Api(110));
        importCleanup = reinterpret_cast<decltype(importCleanup)>(
            Gate(reinterpret_cast<void*>(game + RR::Methods::Friends::ImportCleanup)));
        importError = reinterpret_cast<decltype(importError)>(
            Gate(reinterpret_cast<void*>(game + RR::Methods::Friends::ImportError)));
        importIsSelected = reinterpret_cast<decltype(importIsSelected)>(
            Gate(reinterpret_cast<void*>(game + RR::Methods::Friends::ImportIsSelected)));
        importToggleSelected = reinterpret_cast<decltype(importToggleSelected)>(
            Gate(reinterpret_cast<void*>(game + RR::Methods::Friends::ImportToggleSelected)));
        importEventInvoke = reinterpret_cast<decltype(importEventInvoke)>(
            Gate(reinterpret_cast<void*>(game + RR::Methods::Friends::ImportEventInvoke)));
        importActionConstructor = reinterpret_cast<decltype(importActionConstructor)>(
            Gate(reinterpret_cast<void*>(game + RR::Methods::Friends::ActionConstructor)));
        importErrorActionConstructor = reinterpret_cast<decltype(importErrorActionConstructor)>(
            Gate(reinterpret_cast<void*>(game + RR::Methods::Friends::ErrorActionConstructor)));
        allPromiseConstructor = reinterpret_cast<decltype(allPromiseConstructor)>(
            Gate(reinterpret_cast<void*>(game + RR::Methods::Friends::AllPromiseConstructor)));
        promiseThen = reinterpret_cast<decltype(promiseThen)>(
            Gate(reinterpret_cast<void*>(game + RR::Methods::Friends::PromiseThen)));
        promiseError = reinterpret_cast<decltype(promiseError)>(
            Gate(reinterpret_cast<void*>(game + RR::Methods::Friends::PromiseError)));
        if (!resolveCaptureType || !initializeClass || !sendFriendRequest || !receiveGestureFriend ||
            !gestureOwnedLocally || !gestureObjectExists || !gestureHandTransform ||
            !gestureTransformPosition || !gestureNetworkPlayer || !byteArrayNew || !classMethods ||
            !methodName || !importCleanup || !importError || !importIsSelected || !importToggleSelected ||
            !importEventInvoke || !importActionConstructor || !importErrorActionConstructor ||
            !allPromiseConstructor || !promiseThen || !promiseError ||
            !Hook(RR::Methods::Friends::ImportSelected, reinterpret_cast<void*>(ImportSelectedFriends),
                  reinterpret_cast<void**>(&importSelectedOriginal),
                  "FriendImportModel.NativeSelectedRequests") ||
            !Hook(RR::Methods::Friends::RequestWrapper, reinterpret_cast<void*>(FriendRequest),
                  reinterpret_cast<void**>(&friendRequestOriginal), "Relationships.NativeFriendRequests") ||
            !Hook(RR::Methods::Friends::ToggleRelationship, reinterpret_cast<void*>(ToggleRelationship),
                  reinterpret_cast<void**>(&toggleRelationshipOriginal),
                  "BaseAccountModel.NativeFriendRequests") ||
            !Hook(RR::Methods::Friends::SendGestureRequest, reinterpret_cast<void*>(GestureFriendRequest),
                  reinterpret_cast<void**>(&gestureFriendOriginal), "PlayerParty.NativeHandshakeFriends") ||
            !Hook(RR::Methods::Friends::PartyGesture, reinterpret_cast<void*>(PartyGesture),
                  reinterpret_cast<void**>(&partyGestureOriginal), "PlayerParty.DetectedHandshakeFriends")) {
            MH_Uninitialize();
            return 5;
        }
        if (desktopBounds && byteArrayNew && resolveCaptureType) {
            if (!Hook(RR::Methods::DesktopCapture::Capture, reinterpret_cast<void*>(CaptureDesktop), nullptr,
                      "DesktopCapture.WindowsJPEG")) {
                MH_Uninitialize();
                return 5;
            }
        } else {
            Log("[DesktopCapture] Windows capture initialization failed");
        }
        if ((!networkConfig.roomieRealtimeHost.empty() &&
             !Hook(RR::Methods::Uri::Constructor, reinterpret_cast<void*>(RoomieUriCtor),
                   reinterpret_cast<void**>(&roomieUriCtorOriginal), "Roomie.RealtimeOrigin")) ||
            !Hook(RR::Methods::HTTP::SendRequest, reinterpret_cast<void*>(Send),
                  reinterpret_cast<void**>(&sendOriginal), "HTTPManager.SendRequest") ||
            !Hook(RR::Methods::HTTP::NotifyServerCertificate, reinterpret_cast<void*>(Certificate),
                  reinterpret_cast<void**>(&certificateOriginal),
                  "LegacyTlsAuthentication.NotifyServerCertificate") ||
            !Hook(RR::Methods::HTTP::CallCallback, reinterpret_cast<void*>(Callback),
                  reinterpret_cast<void**>(&callbackOriginal), "HTTPRequest.CallCallback") ||
            (networkConfig.allowUnsignedImages &&
             !Hook(RR::Methods::Images::Verify, reinterpret_cast<void*>(ImageVerify), nullptr,
                   "Images.BNYRIKRSADD")) ||
            (verboseLogging && !Hook(RR::Methods::Netcode::SetOffline, reinterpret_cast<void*>(SetOffline),
                                     reinterpret_cast<void**>(&offlineOriginal), "Netcode.SetOffline")) ||
            !Hook(RR::Methods::Session::FatalQuit, reinterpret_cast<void*>(FatalQuit),
                  reinterpret_cast<void**>(&fatalQuitOriginal),
                  "SessionManager.FatalApplicationQuit.Diagnostic") ||
            !Hook(RR::Methods::Session::ModuleScanDetected, reinterpret_cast<void*>(ModuleScanDetected),
                  nullptr, "CheatManager.ModuleScanDetected") ||
            (suppressDuidMismatch &&
             !Hook(RR::Methods::Session::CheckForDUIDMismatch, reinterpret_cast<void*>(DuidMismatch),
                   reinterpret_cast<void**>(&duidMismatchOriginal), "CheatManager.CheckForDUIDMismatch")) ||
            !Hook(RR::Methods::Circuits::RemoveFunction, reinterpret_cast<void*>(RemoveCircuitFunction),
                  reinterpret_cast<void**>(&removeCircuitFunctionOriginal),
                  "CircuitsV2.RemoveFunction.Lifecycle")) {
            MH_Uninitialize();
            return 5;
        }
        roomieIsInNoCreditMode = reinterpret_cast<decltype(roomieIsInNoCreditMode)>(
            Gate(reinterpret_cast<void*>(game + RR::Methods::Roomie::IsInNoCreditMode)));
        if (!roomieIsInNoCreditMode ||
            !Hook(RR::Methods::Roomie::HasNoEnergy, reinterpret_cast<void*>(RoomieHasNoEnergy),
                  reinterpret_cast<void**>(&roomieHasNoEnergyOriginal),
                  "RoomieTool.NoCreditCompanionActivities") ||
            !Hook(RR::Methods::Roomie::WheelAccess, reinterpret_cast<void*>(RoomieWheelAccess), nullptr,
                  "Roomie.EquipmentWheelNoCreditAccess")) {
            MH_Uninitialize();
            return 5;
        }
        // MinHook's trampoline lives outside the verified GameAssembly call path.
        // Wrap this particular original call in the same measured Unity gate;
        // preserve the callback signature and the noinline wheel caller check.
        roomieHasNoEnergyOriginal = reinterpret_cast<decltype(roomieHasNoEnergyOriginal)>(
            Gate(reinterpret_cast<void*>(roomieHasNoEnergyOriginal)));
        if (!roomieHasNoEnergyOriginal) {
            MH_Uninitialize();
            return 5;
        }
        writerReserve = reinterpret_cast<decltype(writerReserve)>(
            Gate(reinterpret_cast<void*>(game + RR::Methods::DesktopCapture::WriterReserve)));
        if (!writerReserve ||
            !Hook(RR::Methods::DesktopCapture::SendChunk, reinterpret_cast<void*>(SendScreenChunk),
                  reinterpret_cast<void**>(&sendScreenChunkOriginal), "DesktopCapture.SendChunk") ||
            !Hook(RR::Methods::DesktopCapture::SerializeArray, reinterpret_cast<void*>(SerializeScreenArray),
                  reinterpret_cast<void**>(&serializeArrayOriginal), "DesktopCapture.BulkByteArray")) {
            MH_Uninitialize();
            return 5;
        }
        sendScreenChunkOriginal = reinterpret_cast<decltype(sendScreenChunkOriginal)>(
            Gate(reinterpret_cast<void*>(sendScreenChunkOriginal)));
        serializeArrayOriginal = reinterpret_cast<decltype(serializeArrayOriginal)>(
            Gate(reinterpret_cast<void*>(serializeArrayOriginal)));
        if (!sendScreenChunkOriginal || !serializeArrayOriginal) {
            MH_Uninitialize();
            return 5;
        }
        if (settings.verbose) {
            if (!Hook(RR::Methods::DesktopCapture::ReceiveFrame, reinterpret_cast<void*>(ReceiveScreenFrame),
                      reinterpret_cast<void**>(&receiveScreenFrameOriginal),
                      "DesktopCapture.ReceiveFrameTiming")) {
                MH_Uninitialize();
                return 5;
            }
            receiveScreenFrameOriginal = reinterpret_cast<decltype(receiveScreenFrameOriginal)>(
                Gate(reinterpret_cast<void*>(receiveScreenFrameOriginal)));
            if (!receiveScreenFrameOriginal) {
                MH_Uninitialize();
                return 5;
            }
        }
        // Zero is native behavior: do not install a refresh-rate hook at all.
        // Explicit overrides alter presets while keeping adaptive/backpressure logic.
        if (screenShareFps) {
            if (!Hook(RR::Methods::DesktopCapture::Update, reinterpret_cast<void*>(DesktopUpdate),
                      reinterpret_cast<void**>(&desktopUpdateOriginal), "DesktopCapture.RefreshRate")) {
                MH_Uninitialize();
                return 5;
            }
        }
        Log("[DesktopCapture] requested refresh=%d FPS (0 preserves original presets)", screenShareFps);
        // Key replacement accompanies matchmaking's endpoint and server ID; the
        // patch never overrides the room transport address.
        if (!tachyonPublicKey.empty()) {
            if (!Hook(RR::Methods::Tachyon::SetEncryptionInfo, reinterpret_cast<void*>(SetEncryptionInfo),
                      reinterpret_cast<void**>(&setEncryptionInfoOriginal),
                      "Tachyon.SetEncryptionInfo.Plaintext")) {
                MH_Uninitialize();
                return 9;
            }
            if (!Hook(RR::Methods::Tachyon::Constructor, reinterpret_cast<void*>(TachyonCtor),
                      reinterpret_cast<void**>(&tachyonCtorOriginal), "Tachyon.ctor.ConfiguredKey")) {
                MH_Uninitialize();
                return 9;
            }
            if (!Hook(RR::Methods::Tachyon::Connected, reinterpret_cast<void*>(TransportConnected),
                      reinterpret_cast<void**>(&connectedOriginal), "Tachyon.OnClientConnected") ||
                !Hook(RR::Methods::Tachyon::Disconnected, reinterpret_cast<void*>(TransportDisconnected),
                      reinterpret_cast<void**>(&disconnectedOriginal), "Tachyon.OnClientDisconnected") ||
                !Hook(RR::Methods::Tachyon::Failure, reinterpret_cast<void*>(TransportFailure),
                      reinterpret_cast<void**>(&transportFailureOriginal), "Tachyon.OnTransportFailure")) {
                MH_Uninitialize();
                return 8;
            }
        }
        // All function pointers, configuration and endpoint preparation are now
        // complete. Apply queued hooks together. A failed apply is reported; the
        // return value must not be interpreted as a transactional rollback guarantee.
        // Themes resolve by name later (Themes::Start); only gate the il2cpp API now.
        Themes::ResolveApi();
        auto result = MH_ApplyQueued();
        Log("[Build] hooks enabled status=%d", result);
        const bool hookReady = result == MH_OK;
        if (hookReady && !tachyonPublicKey.empty()) {
            Log("[Networking] Tachyon public key configured; matchmaking supplies the endpoint");
            Log("[Networking] room transport connects during room join; title-screen Photon:none is expected "
                "before that connection");
        }
        return hookReady ? 0 : 6;
    }

}
