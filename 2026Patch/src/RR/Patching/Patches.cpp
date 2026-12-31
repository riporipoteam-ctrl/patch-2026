#include "PatchesBase.inc"
#include "DiscordPresence.inc"
#include "JoinTimeoutLogic.h"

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
    // Step 2 (isolated, post-v1.1.95): short reads stay fresh 60 s (the
    // workers' s-maxage), and rooms/lists feeds may additionally paint from
    // a stale copy up to 180 s old instead of blocking on the network.
    // No dedupe, no watchdog, no header changes in this step.
    // Step 4 (poll replay; combined lane stacks it on Step 2 + Step 3
    // gzip): the duo speed digest showed the api
    // label at n=5435 avg 883 ms with durations completing in identical
    // groups of four -- a background poll saturating BestHTTP's per-server
    // connection slots, so every cold page request queues behind polls
    // (Watch lists rows landed ~6-8 s apart, tiles at ~30 s) while the
    // workers answer warm in ~200-340 ms. The known api poll reads below
    // therefore replay locally for a few seconds, exactly like the shipped
    // heartbeat POST replay: friendOnlineStatus 20 s (the worker's own
    // per-caller edge-cache TTL; presence moves on a ~minute heartbeat),
    // relationships/v2/get 15 s, messages/v2/get 5 s (live delivery is the
    // SignalR MessageReceived push; this GET is the durable inbox re-read).
    // Fresh-only, never stale; recognized message/relationship writes drop
    // every short entry via BudgetDropShort. A sampled [Poll] counter in
    // the endpoint inventory names any remaining repeat flood by route.
    // Step 5 (overnight lane C, prepared only, duo-gated): rerun4/5 proved
    // capture never fired at Callback time (budget_replayed=0, every sampled
    // gzip line decoded=nodata get_Data=null) even with the resolved Data
    // offset, so every TTL above replayed nothing. BudgetCapture now
    // reports success and Callback retries it ONCE after callbackOriginal
    // for any budget-cacheable read: if Data materialises when the game
    // parses, the Watch rows already fetched during login/dorm load are
    // captured then, and first Watch open replays them instead of starting
    // the serial row chain cold (prefetch effect, no fabricated requests).
    // Also: progressionEvents record/event/active TTLs (flood defence; the
    // server coherent-zero fix already killed the flood for shipped
    // clients), exact /featuredrooms/current and econ
    // incentivizedreferrals/progress Watch rows. No dedupe, no watchdog,
    // no new threads, no held/deferred requests (v1.1.94 hang lesson):
    // non-critical fan-out is cut by replaying its repeat reads, never by
    // parking a request. Fail-open everywhere.
    static constexpr int kShortTtlSeconds = 60;
    static constexpr int kStaleGraceSeconds = 180;
    struct BudgetEntry {
        void* response = nullptr;
        void* klass = nullptr;
        std::vector<char> body;
        ULONGLONG tick = 0;
        int ttlSeconds = 0;
        bool staleOk = false;
    };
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
            if (lower == "/featuredrooms/current") {
                return kShortTtlSeconds;
            }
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
                    return kShortTtlSeconds;
                }
            }
        }
        if (label == "lists") {
            if (lower.rfind("/algorithmiclists/", 0) == 0 ||
                lower.rfind("/curatedlists/bulk", 0) == 0) {
                return kShortTtlSeconds;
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
                    return kShortTtlSeconds;
                }
            }
            if (lower.rfind("/account/bulk", 0) == 0 && url.find('?') != std::string::npos) {
                return kShortTtlSeconds;
            }
            if (lower.rfind("/account/", 0) == 0) {
                size_t pos = 9;
                while (pos < lower.size() && lower[pos] >= '0' && lower[pos] <= '9') {
                    ++pos;
                }
                if (pos > 9) {
                    const std::string rest = lower.substr(pos);
                    if (rest.empty() || rest == "/bio") {
                        return kShortTtlSeconds;
                    }
                }
            }
        }
        // Api poll reads (Step 4, see header note). Exact paths only: the
        // neighbouring writes (messages send/delete, relationship actions)
        // must always reach the server, and BudgetMutation drops these
        // entries when they succeed.
        if (label == "api") {
            if (lower == "/api/messages/v1/friendonlinestatus" ||
                lower == "/api/messages/v1/favoritefriendonlinestatus") {
                return 20;
            }
            if (lower == "/api/messages/v2/get") {
                return 5;
            }
            if (lower == "/api/relationships/v2/get") {
                return 15;
            }
            // Progression event reads (Step 5): /active is a static scalar,
            // event/<id> immutable per id, record/<id> fresh-only 60 s.
            // Exact digit tails only; xpboosts and neighbours stay live.
            if (lower == "/api/progressionevents/active") {
                return 300;
            }
            static const char* const kProgressionPrefixes[] = {
                "/api/progressionevents/record/",
                "/api/progressionevents/event/",
            };
            for (size_t i = 0; i < 2; ++i) {
                const std::string prefix = kProgressionPrefixes[i];
                if (lower.rfind(prefix, 0) == 0 && lower.size() > prefix.size() &&
                    lower.find_first_not_of("0123456789", prefix.size()) ==
                        std::string::npos) {
                    return i == 0 ? kShortTtlSeconds : 3600;
                }
            }
        }
        if (label == "econ" && lower == "/api/incentivizedreferrals/progress") {
            return kShortTtlSeconds;
        }
        return 0;
    }
    // Data/DataLength offsets resolved by name on the live response class:
    // the hardcoded Data 0x48 (patch-2025 layout) is unverified on 2026 and
    // the old silent body gate meant a wrong offset produced no proof lines
    // at all. Property name first, then the auto-property backing field,
    // then the hardcoded offset; the resolution logs once per class.
    // BudgetBody (capture + replay revalidation) uses this same resolver:
    // with the hardcoded 0x48 it likely never captured at all, which also
    // left every BudgetReplay (incl. Step 4 poll reads) with nothing to
    // replay.
    struct BudgetGzipOffsets {
        uintptr_t data;
        uintptr_t dataLength;
    };
    static uintptr_t BudgetGzipFieldOffset(void* klass, const char* name, const char* backing,
                                           uintptr_t fallback, int32_t alignment, const char** source) {
        if (Themes::apiReady) {
            const int32_t byName = Themes::FieldOffset(klass, name);
            if (byName >= 0x10 && byName < 0x400 && byName % alignment == 0) {
                *source = "name";
                return uintptr_t(byName);
            }
            const int32_t byBacking = Themes::FieldOffset(klass, backing);
            if (byBacking >= 0x10 && byBacking < 0x400 && byBacking % alignment == 0) {
                *source = "backing";
                return uintptr_t(byBacking);
            }
        }
        *source = "fallback";
        return fallback;
    }
    static BudgetGzipOffsets BudgetGzipResolveOffsets(void* response) {
        static std::mutex resolveLock;
        static void* resolvedClass = nullptr;
        static BudgetGzipOffsets resolved{RR::Offsets::HTTPResponse::Data,
                                          RR::Offsets::HTTPResponse::DataLength};
        void* klass = response ? objectClass(response) : nullptr;
        if (!klass) {
            return BudgetGzipOffsets{RR::Offsets::HTTPResponse::Data,
                                     RR::Offsets::HTTPResponse::DataLength};
        }
        std::lock_guard<std::mutex> guard(resolveLock);
        if (klass == resolvedClass) {
            return resolved;
        }
        const char* dataSource = "fallback";
        const char* dataLengthSource = "fallback";
        resolved.data = BudgetGzipFieldOffset(klass, "Data", "<Data>k__BackingField",
                                              RR::Offsets::HTTPResponse::Data, 8, &dataSource);
        resolved.dataLength =
            BudgetGzipFieldOffset(klass, "DataLength", "<DataLength>k__BackingField",
                                  RR::Offsets::HTTPResponse::DataLength, 4, &dataLengthSource);
        if (resolved.data == resolved.dataLength) {
            resolved.dataLength = RR::Offsets::HTTPResponse::DataLength;
            dataLengthSource = "fallback";
        }
        resolvedClass = klass;
        Log("[Budget] gzip offsets data=0x%llx source=%s datalength=0x%llx source=%s",
            static_cast<unsigned long long>(resolved.data), dataSource,
            static_cast<unsigned long long>(resolved.dataLength), dataLengthSource);
        return resolved;
    }
    static bool BudgetBody(void* response, std::vector<char>& body) {
        if (!response) {
            return false;
        }
        const auto address = reinterpret_cast<uintptr_t>(response);
        auto data = *reinterpret_cast<void**>(address + BudgetGzipResolveOffsets(response).data);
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
    static bool BudgetCapture(const std::string& url, void* response, int status) {
        const int ttl = BudgetTtl(url);
        if (!ttl || status != 200 || !response) {
            return false;
        }
        std::vector<char> body;
        if (!BudgetBody(response, body)) {
            static std::atomic<long> captureNodata{0};
            const long n = ++captureNodata;
            if (n == 1 || n % 100 == 0) {
                Log("[Budget] capture nodata count=%ld", n);
            }
            return false;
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
        {
            RR::Config::Url parsed;
            BudgetPath(url, parsed);
            const std::string label = FirstLabel(parsed.host);
            entry.staleOk = label == "rooms" || label == "lists";
        }
        budgetBytes += entry.body.size();
        budgetCache.emplace(url, std::move(entry));
        static std::atomic<long> captureOk{0};
        const long n = ++captureOk;
        if (n == 1 || n % 100 == 0) {
            Log("[Budget] capture ok count=%ld", n);
        }
        return true;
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
            // Fresh replay inside the TTL. Beyond it, rooms/lists feeds may
            // paint stale up to kStaleGraceSeconds: v1.1.94 removed the old
            // ungated grace because pre-action feeds left buttons out of
            // sync, so stale replay is now mutation-gated -- a recognized
            // successful write drops every short-TTL entry (BudgetDropShort)
            // and the post-write fresh window blocks stale answers outright.
            // Accounts/profile reads are fresh-only. Anything older, or any
            // doubt below, goes to the network (fail open).
            const bool fresh = age < static_cast<ULONGLONG>(entry.ttlSeconds) * 1000;
            const bool stale = !fresh && entry.staleOk &&
                               age < static_cast<ULONGLONG>(kStaleGraceSeconds) * 1000 &&
                               now >= budgetFreshUntil.load(std::memory_order_relaxed);
            if (!fresh && !stale) {
                return false;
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
            LogVerbose("[Budget] replay age_ms=%llu stale=%d", age, stale ? 1 : 0);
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
        } else if (label == "api") {
            // Message/relationship writes invalidate the Step 4 poll reads
            // (and every other short entry). Cached reads never reach here:
            // BudgetTtl > 0 already returned false above.
            static const char* const kHints[] = {
                "/api/messages/v2/send", "/api/messages/v1/sendmultiple",
                "/api/messages/v3/delete", "sendfriendrequest", "acceptfriendrequest",
                "removefriend", "addfriend", "/ignore", "/unignore", "/mute", "/unmute",
                "/favorite", "/unfavorite", "/subscribe", "/unsubscribe",
            };
            for (const char* hint : kHints) {
                if (path.find(hint) != std::string::npos) {
                    return true;
                }
            }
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
    // Shared BestHTTP SetHeader(name, value) resolution (verified live in
    // v1.1.94/Step2 logs: method=1). Fail-open: no method, no header change.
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
    // Tell the worker edge cache to rebuild the next read after a write, so it
    // cannot answer with the pre-action public copy.
    static void BudgetNoCache(void* request, const std::string& label) {
        if (!request || GetTickCount64() >= budgetFreshUntil.load(std::memory_order_relaxed)) {
            return;
        }
        if (label != "rooms" && label != "accounts" && label != "lists") {
            return;
        }
        BudgetSetHeader(request, "Cache-Control", "no-cache");
    }
    // Step 6 (laptop join data-timeout lane, duo-gated): on a slow laptop
    // the join fan-out (~70 endpoints after matchmake, duo digest
    // 2026-12-31) collapses the main thread to ~5-6 fps, so room-critical
    // requests queue behind non-critical ones in BestHTTP's per-server
    // slots and can hit their stock timeout before a slot frees. Raise
    // (never lower) Timeout/ConnectTimeout ceilings on join-critical
    // requests only, resolved by name like SetHeader and fail-open on any
    // doubt. No dedupe, no watchdog, no held/deferred requests: the
    // request is forwarded immediately either way. TimeSpan is an int64
    // tick count; runtimeInvoke takes a pointer to the value type, the
    // same pattern Radio.inc uses for UnityWebRequest set_timeout.
    static std::atomic<ULONGLONG> joinWindowUntil{0};
    static void JoinRaiseOne(void* request, const char* getter, const char* setter,
                             int64_t targetSeconds, const char* label) {
        static void* methods[4] = {};
        static bool tried[4] = {};
        const int slot = label[0] == 'T' ? 0 : 2;
        if (!tried[slot]) {
            tried[slot] = true;
            tried[slot + 1] = true;
            methods[slot] = Themes::Method(objectClass(request), getter, 0);
            methods[slot + 1] = Themes::Method(objectClass(request), setter, 1);
            Log("[Join] %s get=%d set=%d", label, !!methods[slot], !!methods[slot + 1]);
        }
        if (!methods[slot] || !methods[slot + 1]) {
            return;
        }
        bool ok = false;
        void* boxed = Themes::Call(methods[slot], request, {}, &ok);
        if (!ok || !boxed) {
            return;
        }
        const int64_t current = Themes::Unbox<int64_t>(boxed, 0);
        const int64_t raised = JoinTimeoutLogic::RaisedTimeoutTicks(current, targetSeconds);
        if (!raised) {
            return;
        }
        int64_t value = raised;
        ok = false;
        Themes::Call(methods[slot + 1], request, {&value}, &ok);
        static std::atomic<long> raiseCount{0};
        const long n = ++raiseCount;
        if (n <= 20 || n % 100 == 0) {
            Log("[Join] %s raised %llds->%llds ok=%d count=%ld", label,
                static_cast<long long>(current / JoinTimeoutLogic::kTicksPerSecond),
                static_cast<long long>(targetSeconds), ok ? 1 : 0, n);
        }
    }
    static void JoinRaiseTimeouts(void* request) {
        JoinRaiseOne(request, "get_Timeout", "set_Timeout",
                     JoinTimeoutLogic::kTimeoutTargetSeconds, "Timeout");
        JoinRaiseOne(request, "get_ConnectTimeout", "set_ConnectTimeout",
                     JoinTimeoutLogic::kConnectTimeoutTargetSeconds, "ConnectTimeout");
    }
    // Step 3 (isolated gzip lane on top of Step 2): ask for gzip on the JSON
    // service labels only, never img/cdn/binary. The workers already serve
    // Content-Encoding: gzip when asked (measured 2026-12-29: gameconfigs
    // 183198 -> 34213 bytes). BestHTTP documents Data as content-decoded, but
    // that is unverified on this build and raw gzip reaching the JSON parser
    // is a v1.1.95 startup-crash suspect, so BudgetGzipVerify below checks
    // every such response body before the game sees it and inflates it
    // itself if BestHTTP did not. No dedupe, no watchdog, no new threads.
    static bool BudgetGzipLabel(const std::string& label) {
        return label == "rooms" || label == "accounts" || label == "lists" || label == "api" ||
               label == "econ" || label == "clubs" || label == "playersettings" || label == "match";
    }
    static void BudgetGzip(void* request, const std::string& label) {
        if (request && BudgetGzipLabel(label)) {
            BudgetSetHeader(request, "Accept-Encoding", "gzip");
        }
    }
    // Minimal RFC 1951/1952 inflate, used only when a body still carries the
    // gzip magic at callback time. Bounded (8 MiB in, 16 MiB out), CRC32 and
    // ISIZE verified; any doubt returns false and the body is left untouched.
    struct GzipBits {
        const unsigned char* data;
        size_t size;
        size_t pos = 0;
        unsigned bitbuf = 0;
        int bitcnt = 0;
        bool ok = true;
        unsigned Bits(int need) {
            while (bitcnt < need) {
                if (pos >= size) {
                    ok = false;
                    return 0;
                }
                bitbuf |= unsigned(data[pos++]) << bitcnt;
                bitcnt += 8;
            }
            const unsigned value = bitbuf & ((1u << need) - 1u);
            bitbuf >>= need;
            bitcnt -= need;
            return value;
        }
    };
    struct GzipHuffman {
        short counts[16] = {};
        short symbols[288] = {};
        bool Build(const unsigned char* lengths, int n) {
            for (int i = 0; i < n; ++i) {
                if (lengths[i] > 15) {
                    return false;
                }
                counts[lengths[i]]++;
            }
            if (counts[0] == n) {
                return false;
            }
            int left = 1;
            for (int len = 1; len <= 15; ++len) {
                left <<= 1;
                left -= counts[len];
                if (left < 0) {
                    return false;
                }
            }
            short offsets[16] = {};
            for (int len = 1; len < 15; ++len) {
                offsets[len + 1] = short(offsets[len] + counts[len]);
            }
            for (int i = 0; i < n; ++i) {
                if (lengths[i]) {
                    symbols[offsets[lengths[i]]++] = short(i);
                }
            }
            return true;
        }
        int Decode(GzipBits& bits) const {
            int code = 0, first = 0, index = 0;
            for (int len = 1; len <= 15; ++len) {
                code |= int(bits.Bits(1));
                if (!bits.ok) {
                    return -1;
                }
                const int count = counts[len];
                if (code - first < count) {
                    return symbols[index + (code - first)];
                }
                index += count;
                first = (first + count) << 1;
                code <<= 1;
            }
            return -1;
        }
    };
    static bool GzipInflate(const unsigned char* in, size_t inSize, std::vector<char>& out) {
        static const short kLenBase[] = {3,  4,  5,  6,  7,  8,  9,  10, 11, 13, 15, 17, 19, 23, 27,
                                         31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
        static const short kLenExtra[] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                          2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
        static const short kDistBase[] = {1,    2,    3,    4,    5,    7,    9,    13,   17,   25,
                                          33,   49,   65,   97,   129,  193,  257,  385,  513,  769,
                                          1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
        static const short kDistExtra[] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6,
                                           6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
        GzipBits bits{in, inSize};
        for (;;) {
            const unsigned last = bits.Bits(1);
            const unsigned type = bits.Bits(2);
            if (!bits.ok || type == 3) {
                return false;
            }
            if (type == 0) {
                bits.bitbuf = 0;
                bits.bitcnt = 0;
                if (bits.pos + 4 > inSize) {
                    return false;
                }
                const unsigned len = in[bits.pos] | (unsigned(in[bits.pos + 1]) << 8);
                const unsigned nlen = in[bits.pos + 2] | (unsigned(in[bits.pos + 3]) << 8);
                bits.pos += 4;
                if (len != (nlen ^ 0xFFFFu) || bits.pos + len > inSize ||
                    out.size() + len > 16u * 1024 * 1024) {
                    return false;
                }
                out.insert(out.end(), in + bits.pos, in + bits.pos + len);
                bits.pos += len;
            } else {
                unsigned char lengths[320] = {};
                int litCount = 288, distCount = 32;
                if (type == 1) {
                    for (int i = 0; i < 144; ++i) lengths[i] = 8;
                    for (int i = 144; i < 256; ++i) lengths[i] = 9;
                    for (int i = 256; i < 280; ++i) lengths[i] = 7;
                    for (int i = 280; i < 288; ++i) lengths[i] = 8;
                    for (int i = 288; i < 320; ++i) lengths[i] = 5;
                } else {
                    litCount = int(bits.Bits(5)) + 257;
                    distCount = int(bits.Bits(5)) + 1;
                    const int codeCount = int(bits.Bits(4)) + 4;
                    if (!bits.ok || litCount > 288 || distCount > 32) {
                        return false;
                    }
                    static const unsigned char kOrder[] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11,
                                                           4,  12, 3, 13, 2, 14, 1, 15};
                    unsigned char codeLengths[19] = {};
                    for (int i = 0; i < codeCount; ++i) {
                        codeLengths[kOrder[i]] = static_cast<unsigned char>(bits.Bits(3));
                    }
                    GzipHuffman codeHuff;
                    if (!bits.ok || !codeHuff.Build(codeLengths, 19)) {
                        return false;
                    }
                    int i = 0;
                    while (i < litCount + distCount) {
                        const int symbol = codeHuff.Decode(bits);
                        if (symbol < 0) {
                            return false;
                        }
                        if (symbol < 16) {
                            lengths[i++] = static_cast<unsigned char>(symbol);
                        } else if (symbol == 16) {
                            if (i == 0) {
                                return false;
                            }
                            const unsigned char prev = lengths[i - 1];
                            int repeat = 3 + int(bits.Bits(2));
                            if (!bits.ok || i + repeat > litCount + distCount) {
                                return false;
                            }
                            while (repeat--) {
                                lengths[i++] = prev;
                            }
                        } else {
                            int repeat = symbol == 17 ? 3 + int(bits.Bits(3)) : 11 + int(bits.Bits(7));
                            if (!bits.ok || i + repeat > litCount + distCount) {
                                return false;
                            }
                            while (repeat--) {
                                lengths[i++] = 0;
                            }
                        }
                    }
                    if (lengths[256] == 0) {
                        return false;
                    }
                }
                GzipHuffman litHuff, distHuff;
                if (!litHuff.Build(lengths, litCount) ||
                    !distHuff.Build(lengths + litCount, distCount)) {
                    return false;
                }
                for (;;) {
                    const int symbol = litHuff.Decode(bits);
                    if (symbol < 0) {
                        return false;
                    }
                    if (symbol < 256) {
                        if (out.size() >= 16u * 1024 * 1024) {
                            return false;
                        }
                        out.push_back(char(symbol));
                    } else if (symbol == 256) {
                        break;
                    } else {
                        const int li = symbol - 257;
                        if (li >= 29) {
                            return false;
                        }
                        const int length = kLenBase[li] + int(bits.Bits(kLenExtra[li]));
                        const int distSymbol = distHuff.Decode(bits);
                        if (!bits.ok || distSymbol < 0 || distSymbol >= 30) {
                            return false;
                        }
                        const size_t dist =
                            size_t(kDistBase[distSymbol]) + bits.Bits(kDistExtra[distSymbol]);
                        if (!bits.ok || dist > out.size() ||
                            out.size() + size_t(length) > 16u * 1024 * 1024) {
                            return false;
                        }
                        for (int i = 0; i < length; ++i) {
                            out.push_back(out[out.size() - dist]);
                        }
                    }
                }
            }
            if (last) {
                return bits.ok;
            }
        }
    }
    static unsigned GzipCrc32(const char* data, size_t size) {
        unsigned crc = 0xFFFFFFFFu;
        for (size_t i = 0; i < size; ++i) {
            crc ^= static_cast<unsigned char>(data[i]);
            for (int bit = 0; bit < 8; ++bit) {
                crc = (crc >> 1) ^ (0xEDB88320u & unsigned(-int(crc & 1)));
            }
        }
        return crc ^ 0xFFFFFFFFu;
    }
    // True only for a complete, CRC-verified gzip member (or members).
    static bool GzipDecode(const unsigned char* in, size_t inSize, std::vector<char>& out) {
        size_t pos = 0;
        out.clear();
        while (pos < inSize) {
            if (inSize - pos < 18 || in[pos] != 0x1F || in[pos + 1] != 0x8B || in[pos + 2] != 8) {
                return false;
            }
            const unsigned flags = in[pos + 3];
            if (flags & 0xE0) {
                return false;
            }
            size_t p = pos + 10;
            if (flags & 4) {
                if (p + 2 > inSize) {
                    return false;
                }
                p += 2 + (in[p] | (size_t(in[p + 1]) << 8));
            }
            if (flags & 8) {
                while (p < inSize && in[p]) ++p;
                ++p;
            }
            if (flags & 16) {
                while (p < inSize && in[p]) ++p;
                ++p;
            }
            if (flags & 2) {
                p += 2;
            }
            if (p >= inSize || inSize - p < 8) {
                return false;
            }
            // Trailer is the last 8 bytes of this member; a single member is
            // what the workers send, so inflate up to inSize-8 and verify.
            const size_t memberStart = out.size();
            if (!GzipInflate(in + p, inSize - p - 8, out)) {
                return false;
            }
            const unsigned char* trailer = in + inSize - 8;
            const unsigned crc = unsigned(trailer[0]) | (unsigned(trailer[1]) << 8) |
                                 (unsigned(trailer[2]) << 16) | (unsigned(trailer[3]) << 24);
            const unsigned isize = unsigned(trailer[4]) | (unsigned(trailer[5]) << 8) |
                                   (unsigned(trailer[6]) << 16) | (unsigned(trailer[7]) << 24);
            if (GzipCrc32(out.data() + memberStart, out.size() - memberStart) != crc ||
                (out.size() - memberStart) % 0x100000000ull != isize) {
                return false;
            }
            pos = inSize;
        }
        return !out.empty();
    }
    // Managed string as lower-case ASCII, bounded; empty on any doubt.
    // String layout: length +0x10, UTF-16 characters +0x14.
    static std::string BudgetManagedLower(void* value) {
        if (!value) {
            return std::string();
        }
        const int length = *reinterpret_cast<int*>(reinterpret_cast<uintptr_t>(value) + 0x10);
        if (length < 1 || length > 32) {
            return std::string();
        }
        const auto chars = reinterpret_cast<const wchar_t*>(reinterpret_cast<uintptr_t>(value) + 0x14);
        std::string out;
        for (int i = 0; i < length; ++i) {
            out += chars[i] < 128 ? char(chars[i]) : '?';
        }
        return RR::Config::Lower(out);
    }
    // Content-Encoding response header via BestHTTP's own accessors, sampled
    // for the proof log only: GetFirstHeaderValue first, GetHeaderValues as
    // the cross-check/fallback (a null, empty or failed first read still
    // consults the list accessor before the header is called absent).
    static std::string BudgetContentEncoding(void* response) {
        static std::mutex resolveLock;
        static void* getFirstHeaderValue = nullptr;
        static void* getHeaderValues = nullptr;
        static bool tried = false;
        {
            std::lock_guard<std::mutex> guard(resolveLock);
            if (!tried) {
                tried = true;
                if (Themes::apiReady) {
                    void* klass = objectClass(response);
                    getFirstHeaderValue = Themes::Method(klass, "GetFirstHeaderValue", 1);
                    getHeaderValues = Themes::Method(klass, "GetHeaderValues", 1);
                }
                Log("[Budget] gzip GetFirstHeaderValue method=%d", !!getFirstHeaderValue);
                Log("[Budget] gzip GetHeaderValues method=%d", !!getHeaderValues);
            }
        }
        if (getFirstHeaderValue) {
            bool ok = false;
            void* value =
                Themes::Call(getFirstHeaderValue, response, {Themes::Str("content-encoding")}, &ok);
            const std::string encoding = ok ? BudgetManagedLower(value) : std::string();
            if (!encoding.empty()) {
                return encoding;
            }
            if (ok && !value && !getHeaderValues) {
                return "none";
            }
        }
        if (!getHeaderValues) {
            return "unknown";
        }
        bool ok = false;
        void* list = Themes::Call(getHeaderValues, response, {Themes::Str("content-encoding")}, &ok);
        if (!ok || !list) {
            return "none";
        }
        // List<string>: items +0x10, count +0x18.
        const int count = *reinterpret_cast<int*>(reinterpret_cast<uintptr_t>(list) + 0x18);
        auto items = *reinterpret_cast<void**>(reinterpret_cast<uintptr_t>(list) + 0x10);
        if (!items || count < 1 || count > 4) {
            return "none";
        }
        auto first = *reinterpret_cast<void**>(reinterpret_cast<uintptr_t>(items) +
                                               RR::Offsets::ManagedArray::Data);
        if (!first) {
            return "none";
        }
        const std::string encoding = BudgetManagedLower(first);
        return encoding.empty() ? "unknown" : encoding;
    }
    // Sampled nodata diagnostic only: what the get_Data getter itself
    // returns (byte count, or null/failed/nomethod), so a field-offset miss
    // is distinguishable from a genuinely empty body in the proof log.
    static std::string BudgetGzipGetterState(void* response) {
        static std::mutex resolveLock;
        static void* getData = nullptr;
        static bool tried = false;
        {
            std::lock_guard<std::mutex> guard(resolveLock);
            if (!tried) {
                tried = true;
                if (Themes::apiReady) {
                    getData = Themes::Method(objectClass(response), "get_Data", 0);
                }
                Log("[Budget] gzip get_Data method=%d", !!getData);
            }
        }
        if (!getData) {
            return "nomethod";
        }
        bool ok = false;
        void* data = Themes::Call(getData, response, {}, &ok);
        if (!ok) {
            return "failed";
        }
        if (!data) {
            return "null";
        }
        const int length = *reinterpret_cast<int*>(reinterpret_cast<uintptr_t>(data) +
                                                   RR::Offsets::ManagedArray::Length);
        return std::to_string(length);
    }
    // Runs in the Callback hook before BudgetCapture and before the game's
    // own callback: if the body is still raw gzip, replace Data with the
    // inflated bytes so neither the JSON parser nor the budget cache ever
    // sees compressed bytes. Sampling (first per label, then every 100th)
    // sits above every gate, so a missing response or body still leaves a
    // decoded=noresponse/nodata proof line instead of silence; inflate
    // failures always log.
    static void BudgetGzipVerify(void* response, const std::string& label, int status) {
        if (!BudgetGzipLabel(label)) {
            return;
        }
        static std::mutex gzipLogLock;
        static std::map<std::string, long> gzipSeen;
        long seen = 0;
        {
            std::lock_guard<std::mutex> guard(gzipLogLock);
            seen = ++gzipSeen[label];
        }
        const bool sample = seen == 1 || seen % 100 == 0;
        if (!response) {
            if (sample) {
                Log("[Budget] gzip label=%s status=%d decoded=noresponse", label.c_str(), status);
            }
            return;
        }
        const BudgetGzipOffsets offsets = BudgetGzipResolveOffsets(response);
        auto dataField =
            reinterpret_cast<void**>(reinterpret_cast<uintptr_t>(response) + offsets.data);
        void* data = *dataField;
        const int length = data ? *reinterpret_cast<int*>(reinterpret_cast<uintptr_t>(data) +
                                                          RR::Offsets::ManagedArray::Length)
                                : -1;
        if (!data || length <= 0 || length > 8 * 1024 * 1024) {
            if (sample) {
                Log("[Budget] gzip label=%s status=%d encoding=%s body_bytes=%d decoded=nodata "
                    "get_Data=%s",
                    label.c_str(), status, BudgetContentEncoding(response).c_str(), length,
                    BudgetGzipGetterState(response).c_str());
            }
            return;
        }
        const auto bytes = reinterpret_cast<const unsigned char*>(reinterpret_cast<uintptr_t>(data) +
                                                                  RR::Offsets::ManagedArray::Data);
        if (length < 3 || bytes[0] != 0x1F || bytes[1] != 0x8B || bytes[2] != 8) {
            if (sample) {
                Log("[Budget] gzip label=%s status=%d encoding=%s body_bytes=%d decoded=plain",
                    label.c_str(), status, BudgetContentEncoding(response).c_str(), length);
            }
            return;
        }
        std::vector<char> decoded;
        if (!GzipDecode(bytes, size_t(length), decoded) || !byteArrayNew) {
            Log("[Budget] gzip label=%s status=%d encoding=%s body_bytes=%d decoded=FAILED",
                label.c_str(), status, BudgetContentEncoding(response).c_str(), length);
            return;
        }
        void* replacement = byteArrayNew(objectClass(data), decoded.size());
        if (!replacement) {
            Log("[Budget] gzip label=%s status=%d body_bytes=%d decoded=FAILED alloc", label.c_str(),
                status, length);
            return;
        }
        memcpy(reinterpret_cast<char*>(replacement) + RR::Offsets::ManagedArray::Data, decoded.data(),
               decoded.size());
        *dataField = replacement;
        writeBarrier(dataField, replacement);
        *reinterpret_cast<int*>(reinterpret_cast<uintptr_t>(response) + offsets.dataLength) =
            int(decoded.size());
        Log("[Budget] gzip label=%s status=%d encoding=%s wire_bytes=%d decoded_bytes=%zu "
            "decoded=inflated",
            label.c_str(), status, BudgetContentEncoding(response).c_str(), length, decoded.size());
    }
    static void* Send(void* request, void* method) {
        // First RecNet request runs on the main thread after IL2CPP init: set up themes once.
        // Themes scrapped (owner, 2026-12-08): their Graphic/TMP/Button/Canvas hooks stay off so
        // they cannot recolour or swallow game UI such as the Maker Pen palette.
        // Themes::Start();
        QuitFix::Start();
        TextFix::Start();
        // 4K share-camera capture (owner order 2026-12-31). After
        // TextFix::Start so codeSlot is resolved; fail-open inside.
        Camera4K::Start();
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
                    // Full-view sharecamera fetches (explicit width/height
                    // >=720) get the stored 4K original; tile fetches stay
                    // byte-identical. See Camera4KLogic::RewritePhotoUrl.
                    const bool photoRewritten = Camera4K::RewritePhotoUrl(url);
                    // Snapshot the latch and candidacy before rewriting: a
                    // concurrent latch must not split this request between
                    // the primary rewrite and the failover budget rule, and
                    // the rewritten failover URL is no longer a candidate.
                    const bool latched = failedOver.load(std::memory_order_acquire);
                    const bool failoverCandidate = networkConfig.IsFailoverCandidate(url);
                    // photoRewritten must also replace the Uri: an already-
                    // discovered img host needs no host rewrite, so without
                    // this the width change would never reach the wire.
                    const bool rewritten = networkConfig.Rewrite(url, latched) || photoRewritten;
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
                        // v1.1.94: the in-flight coalescing that held duplicate
                        // Watch requests on a raw request pointer is removed: a
                        // cancelled/collected leader left followers hung forever
                        // (pages stuck loading). Duplicate feeds go to the
                        // worker's edge cache instead.
                        BudgetGzip(request, timingLabel);
                        BudgetNoCache(request, timingLabel);
                        // Step 6: join-critical timeout ceilings + join
                        // window marker for [Timing] in-flight evidence.
                        {
                            const std::string joinPath =
                                RR::Config::Lower(BudgetPath(url, parsed));
                            if (JoinTimeoutLogic::IsJoinStart(timingLabel, joinPath)) {
                                joinWindowUntil.store(GetTickCount64() + 45000,
                                                      std::memory_order_relaxed);
                                Log("[Join] matchmake start; 45s join window");
                            }
                            if (JoinTimeoutLogic::IsJoinCritical(timingLabel, joinPath)) {
                                JoinRaiseTimeouts(request);
                            }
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
        // Step 5: a cacheable read whose body was invisible before the
        // game's callback gets one capture retry after it (see header).
        std::string pendingCaptureUrl;
        void* pendingCaptureResponse = nullptr;
        int pendingCaptureStatus = -1;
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
                size_t inflight = 0;
                {
                    std::lock_guard<std::mutex> guard(budgetLock);
                    auto timing = requestStart.find(request);
                    if (timing != requestStart.end()) {
                        started = timing->second;
                        requestStart.erase(timing);
                    }
                    inflight = requestStart.size();
                }
                RR::Config::Url timingUrl;
                const std::string label =
                    RR::Config::ParseUrl(url, timingUrl) ? FirstLabel(timingUrl.host) : std::string("?");
                const ULONGLONG duration = started ? now - started : 0;
                if (started && (duration >= 800 || verboseLogging)) {
                    // Step 6: inflight = timed requests still outstanding
                    // at this callback (BestHTTP slot-saturation evidence);
                    // join=1 inside the 45s matchmake window.
                    Log("[Timing] %s status=%d ms=%llu inflight=%zu join=%d", label.c_str(),
                        status, duration, inflight,
                        now < joinWindowUntil.load(std::memory_order_relaxed) ? 1 : 0);
                }
                ObserveFailover(url, status);
                // v1.1.94: a Cloudflare route that hangs and eventually answers
                // 200 never tripped the failover latch; count slow answers as a
                // failure so the session moves to CMO instead of stalling UI.
                if (started && duration >= 6000 && status > 0 && status < 400) {
                    ObserveFailover(url, 503);
                }
                BudgetGzipVerify(reinterpret_cast<void*>(response), label, status);
                if (!BudgetCapture(url, reinterpret_cast<void*>(response), status) &&
                    status == 200 && BudgetTtl(url) > 0) {
                    pendingCaptureUrl = url;
                    pendingCaptureResponse = reinterpret_cast<void*>(response);
                    pendingCaptureStatus = status;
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
                    static std::map<std::string, long> seen;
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
                    auto found = seen.find(key);
                    if (found == seen.end()) {
                        if (seen.size() < 2000) {
                            seen.emplace(key, 1);
                            Log("[Endpoint] %s", key.c_str());
                        }
                    } else if (++found->second % 500 == 0) {
                        // Step 4 proof: name any route still flooding the
                        // connection pool after poll replay (digits masked,
                        // query dropped, same key as [Endpoint]).
                        Log("[Poll] %s count=%ld", key.c_str(), found->second);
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
        if (!pendingCaptureUrl.empty()) {
            try {
                const bool ok = BudgetCapture(pendingCaptureUrl, pendingCaptureResponse,
                                              pendingCaptureStatus);
                static std::atomic<long> afterCallback{0};
                const long n = ++afterCallback;
                if (n == 1 || n % 100 == 0) {
                    Log("[Budget] capture-after-callback %s count=%ld", ok ? "ok" : "nodata", n);
                }
            } catch (...) {
                Log("[Budget] capture-after-callback failed; request already delivered");
            }
        }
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
        if (hookReady) {
            DiscordPresence::Start(settings.discordRichPresence);
        }
        if (hookReady && !tachyonPublicKey.empty()) {
            Log("[Networking] Tachyon public key configured; matchmaking supplies the endpoint");
            Log("[Networking] room transport connects during room join; title-screen Photon:none is expected "
                "before that connection");
        }
        return hookReady ? 0 : 6;
    }

}
