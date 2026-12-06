// Flux Rec owner tools in Settings > Dev Only (included inside namespace Themes).
// Native port of the plugin-era OwnerTools.cs. Cards are clones of the game's own
// Graphics Quality option card (same look). They appear only after
// GET /api/admin/v1/whoami returns 200, which the server allows only for the owner
// accounts (@Ripo6000, @FluxRec); every action is checked server-side again.
// Event-driven: built the frame after the "FPS Monitor" label enables. HTTP runs on a
// worker thread (WinHTTP); results are applied on the main thread by the pump.

namespace DevOnly {
    static const char* const ToolNames[] = {"+10,000 Tokens", "+5 Room Boosts", "+5 Levels (XP)", "Refresh"};
    static const char* const ActionNames[] = {"Moderator", "Developer", "Remove Rank", "+1,000 Tokens", "Send Gift",
                                              "Timeout 1h", "Ban", "Unban", "Voice Ban 1h", "Remove Voice Ban",
                                              "+5 Room Boosts", "+5 Levels (XP)"};
    static constexpr int PlayerSlots = 8;
    static const char* const SlotNames[PlayerSlots] = {"-", "-", "-", "-", "-", "-", "-", "-"};

    static std::mutex lock;
    static std::string apiBase, authHeader;   // captured from the game's own /api/ traffic
    static int ownerState = 0;                // 0 unknown, 1 owner, -1 not owner, 2 checking
    static std::string me;
    static ULONGLONG nextWhoami = 0;
    static bool loggedTrigger = false;
    static void* pendingFps = nullptr;
    static void *toolsCard, *playersCard, *actionsCard, *toolsTitle, *playersTitle, *actionsTitle;
    static std::vector<void*> toolOpts, toolLabels, playerOpts, playerLabels, actionOpts, actionLabels;
    static std::vector<std::string> players;
    static std::string selected;

    struct Result { int kind; int code; std::string body; std::string ok; };
    static std::vector<Result> results;       // guarded by lock
    enum { KWhoami = 1, KOnline = 2, KAction = 3, KPlusPrice = 4, KPlusBuy = 5 };
    // Flux Rec Plus buy card (every player): Settings > Visuals, under Themes.
    static const char* const PlusNames[] = {"Buy Flux Rec Plus", "Refresh Price"};
    static void *plusCard = nullptr, *plusTitle = nullptr;
    static std::vector<void*> plusOpts, plusLabels;
    static int plusPrice = 10000;
    static void PlusClick(int idx);

    // ---- capture (called from the HTTP Send hook, main thread) -----------------
    static void* mHeader = nullptr;
    static void Capture(void* request, const std::string& url) {
        size_t scheme = url.find("://");
        if (scheme == std::string::npos) return;
        size_t pathAt = url.find('/', scheme + 3);
        if (pathAt == std::string::npos || url.compare(pathAt, 5, "/api/") != 0) return;
        std::string base = url.substr(0, pathAt);
        // Only the api host: econ/www/videos/commerce also serve /api/ paths, and a whoami sent
        // there 404s (that kept Dev Only from ever unlocking).
        if (url.compare(scheme + 3, 4, "api.") != 0) return;
        if (!mHeader && apiReady) mHeader = Method(objectClass(request), "GetFirstHeaderValue", 1);
        std::string auth;
        if (mHeader) {
            void* v = Call(mHeader, request, {Str("Authorization")});
            if (v) {
                int32_t len = At<int32_t>(v, 0x10);
                const wchar_t* w = reinterpret_cast<const wchar_t*>((uintptr_t)v + 0x14);
                for (int32_t i = 0; i < len && i < 4096; ++i) auth.push_back(char(w[i] < 128 ? w[i] : '?'));
            }
        }
        std::lock_guard<std::mutex> g(lock);
        apiBase = base;
        if (!auth.empty()) {
            if (auth != authHeader && ownerState == -1) ownerState = 0;  // account switch: re-check
            authHeader = auth;
        }
    }

    // ---- HTTP worker ----------------------------------------------------------------
    struct Job { std::string method, path, body, ok; int kind; std::string base, auth; };
    static DWORD WINAPI Worker(LPVOID p) {
        Job* job = static_cast<Job*>(p);
        Result r{job->kind, 0, "", job->ok};
        std::wstring url(job->base.begin(), job->base.end());
        url += std::wstring(job->path.begin(), job->path.end());
        URL_COMPONENTS uc{};
        uc.dwStructSize = sizeof(uc);
        wchar_t host[256]{}, path[2048]{};
        uc.lpszHostName = host; uc.dwHostNameLength = 255;
        uc.lpszUrlPath = path; uc.dwUrlPathLength = 2047;
        if (WinHttpCrackUrl(url.c_str(), 0, 0, &uc)) {
            HINTERNET s = WinHttpOpen(L"FluxRec", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0);
            HINTERNET c = s ? WinHttpConnect(s, host, uc.nPort, 0) : nullptr;
            std::wstring verb(job->method.begin(), job->method.end());
            HINTERNET q = c ? WinHttpOpenRequest(c, verb.c_str(), path, nullptr, nullptr, nullptr,
                                                 uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0)
                            : nullptr;
            if (q) {
                std::wstring headers = L"Authorization: " + std::wstring(job->auth.begin(), job->auth.end()) +
                                       L"\r\nContent-Type: application/json\r\n";
                BOOL sent = WinHttpSendRequest(q, headers.c_str(), DWORD(-1),
                                               job->body.empty() ? nullptr : (LPVOID)job->body.data(),
                                               DWORD(job->body.size()), DWORD(job->body.size()), 0);
                if (sent && WinHttpReceiveResponse(q, nullptr)) {
                    DWORD status = 0, sz = sizeof(status);
                    WinHttpQueryHeaders(q, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &sz,
                                        nullptr);
                    r.code = int(status);
                    char buf[4096];
                    DWORD got = 0;
                    while (WinHttpReadData(q, buf, sizeof(buf), &got) && got && r.body.size() < 262144) r.body.append(buf, got);
                }
                WinHttpCloseHandle(q);
            }
            if (c) WinHttpCloseHandle(c);
            if (s) WinHttpCloseHandle(s);
        }
        {
            std::lock_guard<std::mutex> g(lock);
            results.push_back(std::move(r));
        }
        delete job;
        return 0;
    }
    static void Send(const char* method, const std::string& path, const std::string& body, int kind, const std::string& ok) {
        Job* job = new Job{method, path, body, ok, kind, "", ""};
        {
            std::lock_guard<std::mutex> g(lock);
            job->base = apiBase; job->auth = authHeader;
        }
        // Econ routes (Flux Rec Plus) live on the econ host next to api.
        if (kind == KPlusPrice || kind == KPlusBuy) {
            size_t at = job->base.find("://api.");
            if (at != std::string::npos) job->base.replace(at + 3, 4, "econ.");
        }
        if (job->base.empty() || job->auth.empty()) { delete job; Log("[Owner] api base/token not seen yet"); return; }
        HANDLE t = CreateThread(nullptr, 0, Worker, job, 0, nullptr);
        if (t) CloseHandle(t); else delete job;
    }
    static std::string Esc(const std::string& v) {
        std::string o;
        for (char ch : v) { if (ch == '"' || ch == '\\') o.push_back('\\'); o.push_back(ch); }
        return o;
    }
    static std::string JsonStr(const std::string& body, const char* key, size_t from = 0, size_t* next = nullptr) {
        std::string k = std::string("\"") + key + "\"";
        size_t at = body.find(k, from);
        if (at == std::string::npos) return "";
        size_t q1 = body.find('"', body.find(':', at + k.size()) + 1);
        size_t q2 = q1 == std::string::npos ? q1 : body.find('"', q1 + 1);
        if (q2 == std::string::npos) return "";
        if (next) *next = q2 + 1;
        return body.substr(q1 + 1, q2 - q1 - 1);
    }

    // ---- UI -----------------------------------------------------------------------------
    static void Status(const std::string& msg) {
        Log("[Owner] %s", msg.c_str());
        if (toolsTitle && Alive(toolsTitle)) SetText(toolsTitle, ("Owner Tools - " + msg).c_str());
    }
    static void ShowPlayers() {
        for (int i = 0; i < PlayerSlots && i < (int)playerLabels.size(); ++i)
            SetText(playerLabels[i], i < (int)players.size() ? ("@" + players[i]).c_str() : "-");
        if (playersTitle) SetText(playersTitle, ("Players online (" + std::to_string(players.size()) + ")").c_str());
    }
    static bool Built() { return toolsCard && Alive(toolsCard); }
    static void Build(void* fpsLabel) {
        // The source card: the game's Graphics Quality card (Visuals page, may be inactive).
        bool inactive = true;
        void* arr = Call(mFindObjects, nullptr, {tTmpText, &inactive});
        void* gq = nullptr;
        for (size_t i = 0; i < ArrayLen(arr) && !gq; ++i)
            if (StrEq(TmpText(ArrayAt(arr, i)), L"Graphics Quality")) gq = ArrayAt(arr, i);
        void* src = gq ? SourceCard(gq) : nullptr;
        if (!src) { Log("[Owner] Graphics Quality card not loaded yet; open Visuals once"); return; }
        // The Dev Only page: the ancestor of the FPS label named like the Visuals page's card
        // container (same Settings page prefab). Fallback: first ancestor among >= 3 siblings.
        void* page = nullptr;
        void* containerName = Call(mGetName, TransformParent(src), {});
        int depth = 0;
        for (void* a = TransformParent(Transform(fpsLabel)); a && depth < 14 && !page; a = TransformParent(a), ++depth)
            if (StrSame(Call(mGetName, a, {}), containerName)) page = a;
        depth = 0;
        for (void* a = TransformParent(Transform(fpsLabel)); a && depth < 10 && !page; a = TransformParent(a), ++depth) {
            void* p = TransformParent(a);
            if (p && Unbox<int32_t>(Call(mChildCount, p, {}), 0) >= 3) page = p;
        }
        if (!page) { Log("[Owner] Dev Only page not found"); return; }
        int32_t at = Unbox<int32_t>(Call(mChildCount, page, {}), 0);
        toolsCard = CloneOptionCard(src, page, at, "FluxOwnerTools", "Owner Tools", ToolNames, 4, 4, 'O', toolOpts,
                                    toolLabels, &toolsTitle);
        playersCard = CloneOptionCard(src, page, at + 1, "FluxOwnerPlayers", "Players online", SlotNames, PlayerSlots, 4,
                                      'P', playerOpts, playerLabels, &playersTitle);
        actionsCard = CloneOptionCard(src, page, at + 2, "FluxOwnerActions", "Player Actions (pick a player)", ActionNames,
                                      12, 4, 'A', actionOpts, actionLabels, &actionsTitle);
        ShowPlayers();
        Send("GET", "/api/admin/v1/players/online", "", KOnline, "");
    }
    static void Post(const char* path, const std::string& body, const std::string& ok) {
        Status("Working...");
        Send("POST", std::string("/api/admin/v1/") + path, body, KAction, ok);
    }
    static void Click(char tag, int idx) {
        if (tag == 'B') { PlusClick(idx); return; }
        if (ownerState != 1) return;
        std::string self = me.empty() ? "Ripo6000" : me;
        if (tag == 'O') {
            switch (idx) {
                case 0: Post("tokens/grant", "{\"username\":\"" + Esc(self) + "\",\"amount\":10000}", "+10,000 tokens for you"); break;
                case 1: Post("boosts/grant", "{\"username\":\"" + Esc(self) + "\",\"count\":5}", "+5 Room Boosts for you"); break;
                case 2: Post("progression/set", "{\"username\":\"" + Esc(self) + "\",\"add_levels\":5}", "+5 levels for you"); break;
                default: Send("GET", "/api/admin/v1/players/online", "", KOnline, ""); break;
            }
        } else if (tag == 'P') {
            if (idx < (int)players.size()) {
                selected = players[idx];
                if (actionsTitle) SetText(actionsTitle, ("Player Actions (@" + selected + ")").c_str());
            }
        } else if (tag == 'A') {
            if (selected.empty()) { Status("Pick a player first"); return; }
            std::string u = "\"username\":\"" + Esc(selected) + "\"";
            switch (idx) {
                case 0: Post("ranks/set", "{" + u + ",\"rank\":\"community_mod\"}", "@" + selected + " is now a moderator (next login)"); break;
                case 1: Post("ranks/set", "{" + u + ",\"rank\":\"developer\"}", "@" + selected + " is now a developer (next login)"); break;
                case 2: Post("ranks/set", "{" + u + ",\"rank\":\"none\"}", "@" + selected + " rank removed"); break;
                case 3: Post("tokens/grant", "{" + u + ",\"amount\":1000}", "+1,000 tokens to @" + selected); break;
                case 4: Post("gifts/grant", "{" + u + "}", "Gift sent to @" + selected); break;
                case 5: Post("bans/create", "{" + u + ",\"reason\":\"Timed out by Flux Rec staff\",\"duration_minutes\":60}", "@" + selected + " timed out for 1 hour"); break;
                case 6: Post("bans/create", "{" + u + ",\"reason\":\"Banned by Flux Rec staff\",\"duration_minutes\":0}", "@" + selected + " banned"); break;
                case 7: Post("bans/lift", "{" + u + "}", "@" + selected + " unbanned"); break;
                case 8: Post("voiceban/set", "{" + u + ",\"duration_minutes\":60}", "@" + selected + " voice banned for 1 hour"); break;
                case 9: Post("voiceban/set", "{" + u + ",\"duration_minutes\":-1}", "@" + selected + " voice ban removed"); break;
                case 10: Post("boosts/grant", "{" + u + ",\"count\":5}", "+5 Room Boosts to @" + selected); break;
                case 11: Post("progression/set", "{" + u + ",\"add_levels\":5}", "+5 levels to @" + selected); break;
            }
        }
    }
    static void PlusStatus(const std::string& msg) {
        Log("[Plus] %s", msg.c_str());
        if (plusTitle && Alive(plusTitle)) SetText(plusTitle, msg.c_str());
    }
    static void PlusRefresh() {
        Send("GET", "/api/subscriptions/v1/prices", "", KPlusPrice, "");
    }
    static void PlusPriceTitle() {
        char t[96];
        sprintf_s(t, "Flux Rec Plus - %d tokens / 30 days%s", plusPrice, plusPrice < 10000 ? " (weekly deal!)" : "");
        PlusStatus(t);
        if (!plusLabels.empty() && Alive(plusLabels[0])) {
            char b[48];
            sprintf_s(b, "Buy (%d)", plusPrice);
            SetText(plusLabels[0], b);
        }
    }
    // Built by Themes::BuildCard right under the Themes card.
    static void BuildPlus(void* srcCard, void* container, int32_t index) {
        if (plusCard && Alive(plusCard)) return;
        plusCard = CloneOptionCard(srcCard, container, index, "FluxPlusCard", "Flux Rec Plus", PlusNames, 2, 2, 'B',
                                   plusOpts, plusLabels, &plusTitle);
        PlusPriceTitle();
        PlusRefresh();
    }
    static void PlusClick(int idx) {
        if (idx == 0) {
            PlusStatus("Buying Flux Rec Plus...");
            Send("POST", "/api/CampusCard/v1/PurchaseWithTokens", "{}", KPlusBuy, "");
        } else {
            PlusRefresh();
        }
    }
    static void OnFpsLabel(void* label) {
        if (Built()) return;
        pendingFps = label;
        if (!loggedTrigger) { loggedTrigger = true; Log("[Owner] Dev Only page seen (FPS label)"); }
    }
    // Main thread, once per frame: two cheap checks unless something happened.
    static void Pump() {
        if (pendingFps) {
            if (ownerState == 0 && GetTickCount64() >= nextWhoami) {
                bool ready;
                { std::lock_guard<std::mutex> g(lock); ready = !apiBase.empty() && !authHeader.empty(); }
                nextWhoami = GetTickCount64() + 5000;  // never once per frame
                if (ready) { ownerState = 2; Send("GET", "/api/admin/v1/whoami", "", KWhoami, ""); }
                else Log("[Owner] waiting for the game's api token");
            } else if (ownerState == 1) {
                void* label = pendingFps;
                pendingFps = nullptr;
                if (Alive(label) && !Built()) Build(label);
            } else if (ownerState == -1) {
                pendingFps = nullptr;
            }
        }
        std::vector<Result> done;
        {
            std::lock_guard<std::mutex> g(lock);
            if (results.empty()) return;
            done.swap(results);
        }
        for (auto& r : done) {
            if (r.kind == KWhoami) {
                if (r.code == 200) { ownerState = 1; me = JsonStr(r.body, "username"); Log("[Owner] owner tools unlocked for @%s", me.c_str()); }
                else if (r.code == 401 || r.code == 403) { ownerState = -1; Log("[Owner] not an owner account"); }
                else { ownerState = 0; nextWhoami = GetTickCount64() + 30000; Log("[Owner] whoami HTTP %d; retry in 30 s", r.code); }
            } else if (r.kind == KOnline) {
                if (r.code != 200) { Status("Online list failed (HTTP " + std::to_string(r.code) + ")"); continue; }
                players.clear();
                size_t pos = r.body.find("\"players\"");
                size_t next = pos;
                while (pos != std::string::npos) {
                    std::string u = JsonStr(r.body, "username", pos, &next);
                    if (u.empty()) break;
                    players.push_back(u);
                    pos = next;
                }
                ShowPlayers();
                Status(std::to_string(players.size()) + " online");
            } else if (r.kind == KPlusPrice) {
                size_t at = r.body.find("\"TokenPrice\"");
                if (r.code == 200 && at != std::string::npos) {
                    size_t c = r.body.find(':', at);
                    if (c != std::string::npos) plusPrice = atoi(r.body.c_str() + c + 1);
                }
                PlusPriceTitle();
            } else if (r.kind == KPlusBuy) {
                if (r.code == 200) PlusStatus("Flux Rec Plus bought! Sign in again to activate it.");
                else {
                    std::string e = JsonStr(r.body, "error_description");
                    if (e.empty()) e = JsonStr(r.body, "error");
                    PlusStatus("Could not buy: " + (e.empty() ? "HTTP " + std::to_string(r.code) : e));
                }
            } else if (r.kind == KAction) {
                if (r.code == 200) Status(r.ok + " - done");
                else { std::string e = JsonStr(r.body, "error"); Status("Failed: " + (e.empty() ? "HTTP " + std::to_string(r.code) : e)); }
            }
        }
    }
}
