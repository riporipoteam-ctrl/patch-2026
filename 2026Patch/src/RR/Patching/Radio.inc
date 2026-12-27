// Flux Rec Radio (Update 50, tracks 42-50) for the 2026 client.
//
// Included inside namespace Themes, AFTER UiRuntime.inc (which includes
// UltraGraphics.inc), so it reuses the name-resolved il2cpp helpers
// (Call/Method/Image/Clone/CloneOptionCard/...), HookMethod/codeSlot, and
// UiRuntime GCHandle rooting. Re-wired 2026-12-17 onto patch-2026 main
// 0afffda: the staged design chained through Ultra's old Button.Press /
// PerformUpdate hooks, which no longer exist (Ultra is now a native-High
// relabel pumped from UiRuntime's EventSystem.Update, and Themes::Start
// stays OFF). Current wiring: Ultra::Pump calls radioBuildCard(label) on
// its bounded Graphics Quality retries and radioPump() after Tick;
// Ultra::Clear calls radioClearCard() before UiRuntime releases roots;
// clicks use a Button.Press hook installed ONLY when radio is enabled
// (default OFF installs no hook). The card-clone helpers Themes::Start
// used to resolve (mClone/mSetParent/mAddComponent/...) are resolved
// lazily by ResolveCardHelpers on first card build, enabled-only.
// Design: ~/workspace/fluxrec/radio-update50/patch-design.md (slice B).
//
// DEFAULT ON (owner test build v1.1.50). FLUXREC_ENABLE_RADIO=1 or a radio.txt whose
// first token is "1" in %LOCALAPPDATA%\FluxRec\ (theme.txt precedent).
// FLUXREC_DISABLE_RADIO=1 hard-overrides both. Disabled means: no class
// resolution, no card, no Button.Press hook, radioPump/radioBuildCard/
// radioClearCard stay null, so the disabled path is literally the
// pre-radio path plus one env/file read in Send().
//
// NO LOADING-PATH WORK (the 18% lesson): disabled Start() only reads
// env/file. Enabled Start() additionally installs the Button.Press click
// hook (FluxOptR<i> names) in Send(), next to QuitFix/TextFix hook setup.
// Audio classes resolve lazily on the first station pick, on the main
// thread, inside the chained pump. The card is built only when Settings >
// Visuals is open and Ultra's existing pendingLabel pump path fires.
// Consequence: with FLUXREC_DISABLE_ULTRA=1 there is no pump/card route,
// so radio cannot run in v1 even if enabled; Start() logs that dependency.
//
// NATIVE PROP (2026-12-18, owner correction): stations live in the
// native Radio prop track list (Dorm/RecCenter/MakerPen Toys), NOT
// Settings. Probe+extension below: resolve RecRoom.Radio/SFXTrack by
// name, log methods/fields/instances, and ONLY if array is exactly 41
// with native first/last names, swap in a 50-entry array (41 native +
// 9 cloned SFXTracks named FLUX FM..NORTH POLE FM). Native menu then
// shows 42/50..50/50 via GetNowPlayingString; pump detects station
// from that string/label and streams into the prop's own AudioSource.
// Settings card code below is retained dormant (not chained).
// Playback streams into the native prop AudioSource (spatial) the full station mix
// (UnityWebRequestMultimedia.GetAudioClip, AudioType.MPEG,
// DownloadHandlerAudioClip.streamAudio=true set BEFORE SendWebRequest).
// The native 1-41 radio/OST is untouched and keeps playing underneath:
// OST ducking is unsolved (no music source/mixer located yet), so the
// default volume is conservative. Sync: position = (utcNow - epoch) mod
// duration, so every enabled client on a station hears the same point;
// v1 clock is system UTC (NTP-synced), no server fetch, no polling.
//
// Every UnityEngine.UnityWebRequestAudioModule / AudioModule member below
// is UNPROVEN in client 20260323.14 (zero precedent in the patch). First
// enabled run is a discovery run: resolution is all-or-nothing, any miss
// or managed exception logs [Radio] and radio stays off for the session.

namespace Radio {
    // ---- station table (tracks 42-50, full mixes) -------------------------
    // Durations/LUFS from stream/manifest.json (96 kbps CBR encodes,
    // -14.8..-15.0 LUFS). gainDb trims each station to -14 LUFS
    // (gainDb = -14 - measuredLUFS); it is NOT a -14 dB cut on top of
    // normalised files. URLs point at the rrflux GitHub Release tag
    // "radio-update50" (stations uploaded and Range/206-verified
    // 2026-12-17; re-verify assets before any player enable).
    // CBR 96 kbps => 12000 bytes/sec, byte offset maps linearly to time.
    struct Station {
        int id;
        const char* name;
        const char* url;
        double durationSec;
        float gainDb;
        const uint32_t* bounds; // parts+1 byte offsets aligned to MP3 frames
        int parts;
    };
    // v88 radio instant: 15 s frame-aligned byte ranges (<=180,245 bytes
    // per part, ~5.3 MB decoded PCM) for HTTP Range / local part files.
    // Each part decodes as a standalone ~15 s MP3. The old 60 s parts
    // (720 KB / 21 MB PCM) and especially the whole-file local pack
    // (20-32 MB / 576-929 MB PCM) froze the game 5-10 s per switch.
    static const uint32_t kPartBounds42[] = {
        0u, 180244u, 360489u, 540734u, 720979u, 901224u, 1081469u, 1261714u,
        1441959u, 1622204u, 1802449u, 1982693u, 2162938u, 2343183u, 2523428u, 2703673u,
        2883918u, 3064163u, 3244408u, 3424653u, 3604898u, 3785142u, 3965387u, 4145632u,
        4325877u, 4506122u, 4686367u, 4866612u, 5046857u, 5227102u, 5407346u, 5587591u,
        5767836u, 5948081u, 6128326u, 6308571u, 6488816u, 6669061u, 6849306u, 7029551u,
        7209795u, 7390040u, 7570285u, 7750530u, 7930775u, 8111020u, 8291265u, 8471510u,
        8651755u, 8832000u, 9012244u, 9192489u, 9372734u, 9552979u, 9733224u, 9913469u,
        10093714u, 10273959u, 10454204u, 10634449u, 10814693u, 10994938u, 11175183u, 11355428u,
        11535673u, 11715918u, 11896163u, 12076408u, 12256653u, 12436898u, 12617142u, 12797387u,
        12977632u, 13157877u, 13338122u, 13518367u, 13698612u, 13878857u, 14059102u, 14239346u,
        14419591u, 14599836u, 14780081u, 14960326u, 15140571u, 15320816u, 15501061u, 15681306u,
        15861551u, 16041795u, 16222040u, 16402285u, 16582530u, 16762775u, 16943020u, 17123265u,
        17303510u, 17483755u, 17664000u, 17844244u, 18024489u, 18204734u, 18384979u, 18565224u,
        18745469u, 18925714u, 19105959u, 19286204u, 19466449u, 19646693u, 19826938u, 20007183u,
        20187428u, 20367673u, 20547918u, 20728163u, 20908408u, 21088653u, 21268898u, 21449142u,
        21629387u, 21809632u, 21989877u, 22170122u, 22350367u, 22530612u, 22710857u, 22891102u,
        23071346u, 23251591u, 23431836u, 23612081u, 23792326u, 23844362u,
    };
    static const uint32_t kPartBounds43[] = {
        0u, 180244u, 360489u, 540734u, 720979u, 901224u, 1081469u, 1261714u,
        1441959u, 1622204u, 1802449u, 1982693u, 2162938u, 2343183u, 2523428u, 2703673u,
        2883918u, 3064163u, 3244408u, 3424653u, 3604898u, 3785142u, 3965387u, 4145632u,
        4325877u, 4506122u, 4686367u, 4866612u, 5046857u, 5227102u, 5407346u, 5587591u,
        5767836u, 5948081u, 6128326u, 6308571u, 6488816u, 6669061u, 6849306u, 7029551u,
        7209795u, 7390040u, 7570285u, 7750530u, 7930775u, 8111020u, 8291265u, 8471510u,
        8651755u, 8832000u, 9012244u, 9192489u, 9372734u, 9552979u, 9733224u, 9913469u,
        10093714u, 10273959u, 10454204u, 10634449u, 10814693u, 10994938u, 11175183u, 11355428u,
        11535673u, 11715918u, 11896163u, 12076408u, 12256653u, 12436898u, 12617142u, 12797387u,
        12977632u, 13157877u, 13338122u, 13518367u, 13698612u, 13878857u, 14059102u, 14239346u,
        14419591u, 14599836u, 14780081u, 14960326u, 15140571u, 15320816u, 15501061u, 15681306u,
        15861551u, 16041795u, 16222040u, 16402285u, 16582530u, 16762775u, 16943020u, 17123265u,
        17303510u, 17483755u, 17664000u, 17844244u, 18024489u, 18204734u, 18384979u, 18565224u,
        18745469u, 18925714u, 19105959u, 19286204u, 19466449u, 19646693u, 19826938u, 20007183u,
        20187428u, 20367673u, 20547918u, 20728163u, 20908408u, 21088653u, 21268898u, 21449142u,
        21629387u, 21809632u, 21989877u, 22170122u, 22350367u, 22530612u, 22710857u, 22891102u,
        23071346u, 23251591u, 23431836u, 23612081u, 23792326u, 23972571u, 24041848u,
    };
    static const uint32_t kPartBounds44[] = {
        0u, 180244u, 360489u, 540734u, 720979u, 901224u, 1081469u, 1261714u,
        1441959u, 1622204u, 1802449u, 1982693u, 2162938u, 2343183u, 2523428u, 2703673u,
        2883918u, 3064163u, 3244408u, 3424653u, 3604898u, 3785142u, 3965387u, 4145632u,
        4325877u, 4506122u, 4686367u, 4866612u, 5046857u, 5227102u, 5407346u, 5587591u,
        5767836u, 5948081u, 6128326u, 6308571u, 6488816u, 6669061u, 6849306u, 7029551u,
        7209795u, 7390040u, 7570285u, 7750530u, 7930775u, 8111020u, 8291265u, 8471510u,
        8651755u, 8832000u, 9012244u, 9192489u, 9372734u, 9552979u, 9733224u, 9913469u,
        10093714u, 10273959u, 10454204u, 10634449u, 10814693u, 10994938u, 11175183u, 11355428u,
        11535673u, 11715918u, 11896163u, 12076408u, 12256653u, 12436898u, 12617142u, 12797387u,
        12977632u, 13157877u, 13338122u, 13518367u, 13698612u, 13878857u, 14059102u, 14239346u,
        14419591u, 14599836u, 14780081u, 14960326u, 15140571u, 15320816u, 15501061u, 15681306u,
        15861551u, 16041795u, 16222040u, 16402285u, 16582530u, 16762775u, 16943020u, 17123265u,
        17303510u, 17483755u, 17664000u, 17844244u, 18024489u, 18204734u, 18384979u, 18565224u,
        18745469u, 18925714u, 19105959u, 19286204u, 19466449u, 19646693u, 19826938u, 20007183u,
        20187428u, 20367673u, 20547918u, 20728163u, 20908408u, 21088653u, 21268898u, 21449142u,
        21629387u, 21809632u, 21989877u, 22170122u, 22350367u, 22530612u, 22710857u, 22891102u,
        23071346u, 23251591u, 23431836u, 23612081u, 23792326u, 23972571u, 24036832u,
    };
    static const uint32_t kPartBounds45[] = {
        0u, 180244u, 360489u, 540734u, 720979u, 901224u, 1081469u, 1261714u,
        1441959u, 1622204u, 1802449u, 1982693u, 2162938u, 2343183u, 2523428u, 2703673u,
        2883918u, 3064163u, 3244408u, 3424653u, 3604898u, 3785142u, 3965387u, 4145632u,
        4325877u, 4506122u, 4686367u, 4866612u, 5046857u, 5227102u, 5407346u, 5587591u,
        5767836u, 5948081u, 6128326u, 6308571u, 6488816u, 6669061u, 6849306u, 7029551u,
        7209795u, 7390040u, 7570285u, 7750530u, 7930775u, 8111020u, 8291265u, 8471510u,
        8651755u, 8832000u, 9012244u, 9192489u, 9372734u, 9552979u, 9733224u, 9913469u,
        10093714u, 10273959u, 10454204u, 10634449u, 10814693u, 10994938u, 11175183u, 11355428u,
        11535673u, 11715918u, 11896163u, 12076408u, 12256653u, 12436898u, 12617142u, 12797387u,
        12977632u, 13157877u, 13338122u, 13518367u, 13698612u, 13878857u, 14059102u, 14239346u,
        14419591u, 14599836u, 14780081u, 14960326u, 15140571u, 15320816u, 15501061u, 15681306u,
        15861551u, 16041795u, 16222040u, 16402285u, 16582530u, 16762775u, 16943020u, 17123265u,
        17303510u, 17483755u, 17664000u, 17844244u, 18024489u, 18204734u, 18384979u, 18565224u,
        18745469u, 18925714u, 19105959u, 19286204u, 19466449u, 19646693u, 19826938u, 20007183u,
        20187428u, 20367673u, 20547918u, 20728163u, 20908408u, 21088653u, 21268898u, 21449142u,
        21629387u, 21809632u, 21989877u, 22170122u, 22350367u, 22530612u, 22710857u, 22891102u,
        23071346u, 23251591u, 23431836u, 23612081u, 23792326u, 23846243u,
    };
    static const uint32_t kPartBounds46[] = {
        0u, 180244u, 360489u, 540734u, 720979u, 901224u, 1081469u, 1261714u,
        1441959u, 1622204u, 1802449u, 1982693u, 2162938u, 2343183u, 2523428u, 2703673u,
        2883918u, 3064163u, 3244408u, 3424653u, 3604898u, 3785142u, 3965387u, 4145632u,
        4325877u, 4506122u, 4686367u, 4866612u, 5046857u, 5227102u, 5407346u, 5587591u,
        5767836u, 5948081u, 6128326u, 6308571u, 6488816u, 6669061u, 6849306u, 7029551u,
        7209795u, 7390040u, 7570285u, 7750530u, 7930775u, 8111020u, 8291265u, 8471510u,
        8651755u, 8832000u, 9012244u, 9192489u, 9372734u, 9552979u, 9733224u, 9913469u,
        10093714u, 10273959u, 10454204u, 10634449u, 10814693u, 10994938u, 11175183u, 11355428u,
        11535673u, 11715918u, 11896163u, 12076408u, 12256653u, 12436898u, 12617142u, 12797387u,
        12977632u, 13157877u, 13338122u, 13518367u, 13698612u, 13878857u, 14059102u, 14239346u,
        14419591u, 14599836u, 14780081u, 14960326u, 15140571u, 15320816u, 15501061u, 15681306u,
        15861551u, 16041795u, 16222040u, 16402285u, 16582530u, 16762775u, 16943020u, 17123265u,
        17303510u, 17483755u, 17664000u, 17844244u, 18024489u, 18204734u, 18384979u, 18565224u,
        18745469u, 18925714u, 19105959u, 19286204u, 19466449u, 19646693u, 19826938u, 20007183u,
        20187428u, 20367673u, 20547918u, 20728163u, 20908408u, 21088653u, 21268898u, 21449142u,
        21629387u, 21702426u,
    };
    static const uint32_t kPartBounds47[] = {
        0u, 180244u, 360489u, 540734u, 720979u, 901224u, 1081469u, 1261714u,
        1441959u, 1622204u, 1802449u, 1982693u, 2162938u, 2343183u, 2523428u, 2703673u,
        2883918u, 3064163u, 3244408u, 3424653u, 3604898u, 3785142u, 3965387u, 4145632u,
        4325877u, 4506122u, 4686367u, 4866612u, 5046857u, 5227102u, 5407346u, 5587591u,
        5767836u, 5948081u, 6128326u, 6308571u, 6488816u, 6669061u, 6849306u, 7029551u,
        7209795u, 7390040u, 7570285u, 7750530u, 7930775u, 8111020u, 8291265u, 8471510u,
        8651755u, 8832000u, 9012244u, 9192489u, 9372734u, 9552979u, 9733224u, 9913469u,
        10093714u, 10273959u, 10454204u, 10634449u, 10814693u, 10994938u, 11175183u, 11355428u,
        11535673u, 11715918u, 11896163u, 12076408u, 12256653u, 12436898u, 12617142u, 12797387u,
        12977632u, 13157877u, 13338122u, 13518367u, 13698612u, 13878857u, 14059102u, 14239346u,
        14419591u, 14599836u, 14780081u, 14960326u, 15140571u, 15320816u, 15501061u, 15681306u,
        15861551u, 16041795u, 16222040u, 16402285u, 16582530u, 16762775u, 16943020u, 17123265u,
        17303510u, 17483755u, 17664000u, 17844244u, 18024489u, 18204734u, 18384979u, 18565224u,
        18745469u, 18925714u, 19105959u, 19286204u, 19466449u, 19593090u,
    };
    static const uint32_t kPartBounds48[] = {
        0u, 180244u, 360489u, 540734u, 720979u, 901224u, 1081469u, 1261714u,
        1441959u, 1622204u, 1802449u, 1982693u, 2162938u, 2343183u, 2523428u, 2703673u,
        2883918u, 3064163u, 3244408u, 3424653u, 3604898u, 3785142u, 3965387u, 4145632u,
        4325877u, 4506122u, 4686367u, 4866612u, 5046857u, 5227102u, 5407346u, 5587591u,
        5767836u, 5948081u, 6128326u, 6308571u, 6488816u, 6669061u, 6849306u, 7029551u,
        7209795u, 7390040u, 7570285u, 7750530u, 7930775u, 8111020u, 8291265u, 8471510u,
        8651755u, 8832000u, 9012244u, 9192489u, 9372734u, 9552979u, 9733224u, 9913469u,
        10093714u, 10273959u, 10454204u, 10634449u, 10814693u, 10994938u, 11175183u, 11355428u,
        11535673u, 11715918u, 11896163u, 12076408u, 12256653u, 12436898u, 12617142u, 12797387u,
        12977632u, 13157877u, 13338122u, 13518367u, 13698612u, 13878857u, 14059102u, 14239346u,
        14419591u, 14599836u, 14780081u, 14960326u, 15140571u, 15320816u, 15501061u, 15681306u,
        15861551u, 16041795u, 16222040u, 16402285u, 16582530u, 16762775u, 16943020u, 17123265u,
        17303510u, 17483755u, 17664000u, 17844244u, 18024489u, 18204734u, 18384979u, 18565224u,
        18745469u, 18925714u, 19105959u, 19286204u, 19466449u, 19646693u, 19826938u, 20007183u,
        20187428u, 20367673u, 20547918u, 20728163u, 20908408u, 21088653u, 21268898u, 21449142u,
        21542556u,
    };
    static const uint32_t kPartBounds49[] = {
        0u, 180244u, 360489u, 540734u, 720979u, 901224u, 1081469u, 1261714u,
        1441959u, 1622204u, 1802449u, 1982693u, 2162938u, 2343183u, 2523428u, 2703673u,
        2883918u, 3064163u, 3244408u, 3424653u, 3604898u, 3785142u, 3965387u, 4145632u,
        4325877u, 4506122u, 4686367u, 4866612u, 5046857u, 5227102u, 5407346u, 5587591u,
        5767836u, 5948081u, 6128326u, 6308571u, 6488816u, 6669061u, 6849306u, 7029551u,
        7209795u, 7390040u, 7570285u, 7750530u, 7930775u, 8111020u, 8291265u, 8471510u,
        8651755u, 8832000u, 9012244u, 9192489u, 9372734u, 9552979u, 9733224u, 9913469u,
        10093714u, 10273959u, 10454204u, 10634449u, 10814693u, 10994938u, 11175183u, 11355428u,
        11535673u, 11715918u, 11896163u, 12076408u, 12256653u, 12436898u, 12617142u, 12797387u,
        12977632u, 13157877u, 13338122u, 13518367u, 13698612u, 13878857u, 14059102u, 14239346u,
        14419591u, 14599836u, 14780081u, 14960326u, 15140571u, 15320816u, 15501061u, 15681306u,
        15861551u, 16041795u, 16222040u, 16402285u, 16582530u, 16762775u, 16943020u, 17123265u,
        17303510u, 17483755u, 17664000u, 17844244u, 18024489u, 18204734u, 18384979u, 18565224u,
        18745469u, 18925714u, 19105959u, 19286204u, 19466449u, 19646693u, 19826938u, 20007183u,
        20187428u, 20367673u, 20547918u, 20728163u, 20908408u, 21088653u, 21268898u, 21449142u,
        21629387u, 21733146u,
    };
    static const uint32_t kPartBounds50[] = {
        0u, 180244u, 360489u, 540734u, 720979u, 901224u, 1081469u, 1261714u,
        1441959u, 1622204u, 1802449u, 1982693u, 2162938u, 2343183u, 2523428u, 2703673u,
        2883918u, 3064163u, 3244408u, 3424653u, 3604898u, 3785142u, 3965387u, 4145632u,
        4325877u, 4506122u, 4686367u, 4866612u, 5046857u, 5227102u, 5407346u, 5587591u,
        5767836u, 5948081u, 6128326u, 6308571u, 6488816u, 6669061u, 6849306u, 7029551u,
        7209795u, 7390040u, 7570285u, 7750530u, 7930775u, 8111020u, 8291265u, 8471510u,
        8651755u, 8832000u, 9012244u, 9192489u, 9372734u, 9552979u, 9733224u, 9913469u,
        10093714u, 10273959u, 10454204u, 10634449u, 10814693u, 10994938u, 11175183u, 11355428u,
        11535673u, 11715918u, 11896163u, 12076408u, 12256653u, 12436898u, 12617142u, 12797387u,
        12977632u, 13157877u, 13338122u, 13518367u, 13698612u, 13878857u, 14059102u, 14239346u,
        14419591u, 14599836u, 14780081u, 14960326u, 15140571u, 15320816u, 15501061u, 15681306u,
        15861551u, 16041795u, 16222040u, 16402285u, 16582530u, 16762775u, 16943020u, 17123265u,
        17303510u, 17483755u, 17664000u, 17844244u, 18024489u, 18204734u, 18384979u, 18565224u,
        18745469u, 18925714u, 19105959u, 19286204u, 19466449u, 19646693u, 19826938u, 20007183u,
        20187428u, 20367673u, 20547918u, 20728163u, 20908408u, 21088653u, 21268898u, 21449142u,
        21629387u, 21809632u, 21989877u, 22170122u, 22350367u, 22530612u, 22710857u, 22891102u,
        23071346u, 23251591u, 23431836u, 23612081u, 23792326u, 23972571u, 24152816u, 24333061u,
        24513306u, 24693551u, 24873795u, 25054040u, 25234285u, 25414530u, 25594775u, 25775020u,
        25955265u, 26135510u, 26315755u, 26496000u, 26676244u, 26856489u, 27036734u, 27216979u,
        27397224u, 27577469u, 27757714u, 27937959u, 28118204u, 28298449u, 28478693u, 28658938u,
        28839183u, 29019428u, 29199673u, 29379918u, 29560163u, 29740408u, 29920653u, 30100898u,
        30281142u, 30461387u, 30641632u, 30821877u, 31002122u, 31182367u, 31362612u, 31542857u,
        31592385u,
    };
    static constexpr int kStationCount = 9;
    static const Station kStations[kStationCount] = {
        {42, "FLUX FM",
         "https://github.com/riporipoteam-ctrl/rrflux/releases/download/"
         "radio-update50/42-flux-fm.mp3",
         1986.966, 0.8f, kPartBounds42, 133},
        {43, "NEON FM",
         "https://github.com/riporipoteam-ctrl/rrflux/releases/download/"
         "radio-update50/43-neon-fm.mp3",
         2003.421, 1.0f, kPartBounds43, 134},
        {44, "F-ROCK",
         "https://github.com/riporipoteam-ctrl/rrflux/releases/download/"
         "radio-update50/44-f-rock.mp3",
         2003.009, 0.8f, kPartBounds44, 134},
        {45, "LOBBY CLASSICS",
         "https://github.com/riporipoteam-ctrl/rrflux/releases/download/"
         "radio-update50/45-lobby-classics.mp3",
         1987.127, 0.8f, kPartBounds45, 133},
        {46, "VELVET FM",
         "https://github.com/riporipoteam-ctrl/rrflux/releases/download/"
         "radio-update50/46-velvet-fm.mp3",
         1808.478, 0.9f, kPartBounds46, 121},
        {47, "STROBE FM",
         "https://github.com/riporipoteam-ctrl/rrflux/releases/download/"
         "radio-update50/47-strobe-fm.mp3",
         1632.691, 0.9f, kPartBounds47, 109},
        {48, "PERREO FM",
         "https://github.com/riporipoteam-ctrl/rrflux/releases/download/"
         "radio-update50/48-perreo-fm.mp3",
         1795.143, 0.9f, kPartBounds48, 120},
        {49, "RIMO CTRL FM",
         "https://github.com/riporipoteam-ctrl/rrflux/releases/download/"
         "radio-update50/49-rimo-ctrl-fm.mp3",
         1811.021, 0.8f, kPartBounds49, 121},
        {50, "NORTH POLE FM",
         "https://github.com/riporipoteam-ctrl/rrflux/releases/download/"
         "radio-update50/50-north-pole-fm.mp3",
         2632.64, 0.8f, kPartBounds50, 176},
    };
    // Card option labels: index 0 = Off, 1..9 = stations 42..50.
    static const char* const kOptionNames[kStationCount + 1] = {
        "Off",       "FLUX FM",   "NEON FM",   "F-ROCK",       "LOBBY CLASSICS",
        "VELVET FM", "STROBE FM", "PERREO FM", "RIMO CTRL FM", "NORTH POLE FM"};

    // ---- state -------------------------------------------------------------
    static bool enabled = false;
    static float userVol = 0.5f; // radio.txt "vol=0.0-1.0" overrides (duo tuning)
    static int currentPick = 0;  // 0 = Off, 1..9 = station index+1
    enum State { Idle, Buffering, Playing };
    static State state = Idle;
    // Chunked 60 s Range playback state (v1.1.56): the full mix is fetched as
    // a queue of independent frame-aligned MP3 parts, so no single 30-minute
    // AudioClip is ever decoded on the main thread.
    static int partIndex = 0;
    static int requestPart = -1;
    static int prefetchPart = -1;
    static void* prefetchReq = nullptr;
    static void* prefetchClip = nullptr;
    static double prefetchClipLen = 0.0;
    static bool prefetchReady = false;
    static ULONGLONG nextPrefetchAtTick = 0;
    // v88: one speculative part-1 request for the candidate station,
    // started on first sight (before settle); adopted by StartStation.
    static void* specReq = nullptr;
    static int specPick = 0;
    static ULONGLONG specStartTick = 0;
    static ULONGLONG pickStartTick = 0; // candidate seen -> audible log
    static bool keepPlayingWhileBuffering = false;
    static int prevPick = 0;
    static void* retireReq = nullptr;
    static double retireAtDsp = 0.0;
    static double partStartDsp = 0.0;
    static double curClipLen = 0.0;
    static bool paused = false;
    static double pauseAtDsp = 0.0;
    static ULONGLONG pausedAtTick = 0;
    static ULONGLONG prefetchStartTick = 0;
    static uint64_t prefetchLastBytes = 0; // v1.1.70: slow-link prefetch progress
    static ULONGLONG prefetchProgressTick = 0;
    static uint64_t requestLastBytes = 0; // v1.1.70: slow-link buffer progress
    static ULONGLONG requestProgressTick = 0;
    static bool nativeLoopSaved = false;
    static bool nativeLoopWasOn = false;
    static constexpr float kVolumeBump = 1.025f; // +2.5% owner-requested tiny bump
    static void* host = nullptr;       // DontDestroyOnLoad clone holding the source
    static void* source = nullptr;     // AudioSource component on host
    static void* request = nullptr;    // UnityWebRequest (held for whole playback)
    static void* clip = nullptr;       // streaming AudioClip (rooted via source.clip)
    static void* card = nullptr;       // cloned "Flux Radio" card GameObject
    static std::vector<void*> options; // FluxOptR0..9 GameObjects
    static std::vector<void*> optionLabels;
    static void* titleLabel = nullptr;
    static ULONGLONG lastPumpTick = 0;
    static ULONGLONG bufferStartTick = 0;
    static ULONGLONG retryAtTick = 0;   // muted retry time after a stream failure
    static ULONGLONG playingSinceTick = 0;
    static ULONGLONG lastTitleTick = 0;
    static ULONGLONG lastDriftTick = 0;
    static bool sawPlaying = false;
    static bool waitForWrap = false;   // picked <15 s before loop end
    static int seekCorrections = 0;    // bounded per station session
    static int restartFailures = 0;    // bounded consecutive loop restarts
    static bool resolveFailed = false; // latch: never retry-loop resolution
    static bool cardHelpersResolved = false;
    static bool cardHelpersFailed = false; // latch, same reason
    static char lastTitle[96] = "";
    // ---- native Radio prop state -------------------------------------------
    static void *cRadio = nullptr, *cRadioScreen = nullptr, *cSfxTrack = nullptr;
    static void* tRadio = nullptr;
    static int32_t fTracks = -1, fAudioSource = -1, fTrackText = -1;
    static int32_t fFriendly = -1, fClip = -1, fGuid = -1;
    static void* mNowPlaying = nullptr;
    static bool nativeResolved = false, nativeFailed = false, probeLogged = false;
    static ULONGLONG lastNativeScan = 0;
    static void* activeRadio = nullptr;   // instance currently on a station
    static float nativeVol = -1.f;        // prop volume before duck/override
    static void* placeholderClip[9] = {}; // cloned native clips in SFXTracks 42-50
    static int nativeStationSeen = 0;     // last detected 42..50, 0 = native/off
    // v1.1.57: debounce/epoch selection, native-overwrite guard, background audio.
    static int pendingNativeTrack = 0;      // raw now-playing track number seen, not yet applied
    static ULONGLONG pendingNativeSince = 0;
    static int appliedNativeTrack = 0;      // raw now-playing track number of the applied station
    static void* pendingNativeInst = nullptr;
    static int radioPendingTrack = 0;       // raw track number matching radioPendingPick
    static ULONGLONG lastFullSceneScan = 0;
    static ULONGLONG lastSoundTick = 0;     // last tick the AudioSource was actually playing
    static ULONGLONG lastClipCheckTick = 0; // throttle for clip-ownership reassert
    static bool bgTick = false;             // Pump is running from the Win32 background timer
    static int stationEpoch = 0;            // +1 on every StartStation
    static void* ownedSourceClip = nullptr; // clip we last assigned to source
    static bool nativeRadioDisabled = false;
    static void* mSetEnabled = nullptr;
    static void* mGetEnabled = nullptr;
    static void* mAppSetRunInBackground = nullptr;
    static void* mListenerSetPause = nullptr;
    static void* mListenerGetPause = nullptr;
    static bool bgAudioLogged = false;
    // v1.1.67: drive the pump from a Win32 window timer as well as EventSystem.Update.
    // When the game is unfocused/minimized Unity can stop calling MonoBehaviour.Update
    // even with runInBackground requested; the main-thread message loop keeps running,
    // so a WM_TIMER on the game window keeps 60 s chunks transitioning and audio alive.
    static HWND bgTimerHwnd = nullptr;
    static WNDPROC bgOldWndProc = nullptr;
    static UINT_PTR bgTimerId = 0;
    static bool inPump = false;
    static bool timerPeriodRaised = false;
    // v1.1.67: players on new accounts can see a shorter native OST list (8 tracks
    // in Orientation, 41 in the Dorm). Extend whatever native list a Radio prop
    // carries instead of gating on exactly 41; remember the base per instance.
    struct RadioExtInfo { void* inst; int base; };
    static std::vector<RadioExtInfo> radioExt;
    static void TrackNameAscii(void* track, char* buf, int cap);
    static int FindRadioBase(void* inst) {
        if (inst) {
            for (const auto& e : radioExt) {
                if (e.inst == inst) return e.base;
            }
        }
        return -1;
    }
    static int BaseForRadio(void* inst) {
        int base = FindRadioBase(inst);
        return base > 0 ? base : 41;
    }
    static void ForgetRadioExt(void* inst) {
        for (size_t i = 0; i < radioExt.size();) {
            if (radioExt[i].inst == inst) {
                radioExt[i] = radioExt.back();
                radioExt.pop_back();
            } else {
                ++i;
            }
        }
    }
    // v1.1.68: verify against the live tracks array instead of trusting the
    // pointer map. A destroyed room's Radio can share an address with the next
    // room's prop; the length + first station name check catches that and makes
    // the extension re-apply (every room/radio prop, not only the first one).
    static bool IsRadioExtended(void* inst) {
        int base = FindRadioBase(inst);
        if (base < 1) return false;
        void* tracks = At<void*>(inst, fTracks);
        if (!tracks || ArrayLen(tracks) != size_t(base + kStationCount)) return false;
        char first[64] = "";
        TrackNameAscii(ArrayAt(tracks, size_t(base)), first, sizeof(first));
        if (strcmp(first, kStations[0].name) != 0) return false;
        return true;
    }
    static bool IsStationTrack(int track, void* inst = nullptr) {
        if (track <= 0) return false;
        int base = BaseForRadio(inst ? inst : activeRadio);
        return track > base && track <= base + kStationCount;
    }
    static int StationPickForTrack(int track, void* inst = nullptr) {
        int base = BaseForRadio(inst ? inst : activeRadio);
        return (track > base && track <= base + kStationCount) ? track - base : 0;
    }

    // ---- resolved audio APIs (lazy, first pick only) ------------------------
    static bool audioResolved = false;
    static void *mGetAudioClip, *mHandlerSetStream, *mHandlerGetClip;
    static void *mReqGetHandler, *mReqSend, *mReqIsDone, *mReqResult, *mReqDownloaded, *mReqError,
        *mReqDispose, *mReqSetTimeout, *mReqSetHeader;
    static void *mSrcSetClip, *mSrcPlay, *mSrcPlayOneShot, *mSrcStop, *mSrcSetVolume, *mSrcSetLoop, *mSrcGetLoop,
        *mSrcSetTime, *mSrcGetTime, *mSrcIsPlaying, *mSrcSetSpatialBlend, *mSrcSetPlayOnAwake;
    static void *mSettingsDspTime;
    static void *mClipLength, *mDontDestroyOnLoad, *mSrcGetVolume, *mSrcGetClip;
    static void* tAudioSource = nullptr;

    static double SystemUtcNow() {
        FILETIME ft{};
        GetSystemTimeAsFileTime(&ft);
        uint64_t ticks = (uint64_t(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
        // FILETIME epoch 1601-01-01, 100 ns ticks; unix epoch offset in ticks.
        return double(ticks - 116444736000000000ULL) / 10000000.0;
    }
    static double DspNow() {
        if (mSettingsDspTime) {
            bool ok = false;
            double d = Unbox<double>(Call(mSettingsDspTime, nullptr, {}, &ok), 0.0);
            if (ok) {
                return d;
            }
        }
        return double(GetTickCount64()) / 1000.0;
    }
    static float StationVolume(const Station& s) {
        float gainDb = (std::max)(-6.f, (std::min)(6.f, s.gainDb));
        float v = userVol * powf(10.f, gainDb / 20.f) * kVolumeBump;
        return (std::max)(0.f, (std::min)(1.f, v));
    }

    static void SetTitle(const char* text) {
        if (!titleLabel || !Alive(titleLabel)) {
            return;
        }
        if (!strcmp(lastTitle, text)) {
            return; // only write on change
        }
        strncpy_s(lastTitle, text, _TRUNCATE);
        SetText(titleLabel, text);
    }
    static void TitleForState() {
        char buf[96];
        if (state == Buffering && currentPick >= 1 && currentPick <= kStationCount) {
            sprintf_s(buf, "Flux Radio - tuning %s...", kStations[currentPick - 1].name);
        } else if (state == Playing && currentPick >= 1 && currentPick <= kStationCount) {
            // No per-track cue sheet exists for the full mixes yet, so the
            // title carries station identity only; do not invent track names.
            sprintf_s(buf, "Flux Radio - %d %s", kStations[currentPick - 1].id,
                      kStations[currentPick - 1].name);
        } else {
            sprintf_s(buf, "Flux Radio");
        }
        SetTitle(buf);
    }

    // Selection indicator walk, same mechanism as Ultra::SetIndicator,
    // bounded to our 10 options and a capped graphic list per option.
    static void RefreshSelection() {
        for (size_t i = 0; i < options.size() && i <= size_t(kStationCount); ++i) {
            void* opt = options[i];
            if (!opt || !Alive(opt)) {
                continue;
            }
            bool sel = int(i) == currentPick;
            void* arr = ComponentsIn(opt, tGraphic);
            size_t n = (std::min)(ArrayLen(arr), size_t(128));
            for (size_t j = 0; j < n; ++j) {
                void* g = ArrayAt(arr, j);
                if (!g || IsTmpNs(objectClass(g))) {
                    continue;
                }
                void* go = GameObjectOf(g);
                if (go && go != opt && IsIndicator(Call(mGetName, go, {}))) {
                    Call(mSetActive, go, {&sel});
                }
            }
        }
    }

    // ---- resolution ----------------------------------------------------------
    // All-or-nothing (timeout setter optional). Logs each missing member so
    // the first duo run names exactly what this client stripped, if anything.
    static bool ResolveAudio() {
        if (audioResolved) {
            return true;
        }
        if (resolveFailed) {
            return false;
        }
        void* audioReqImg = Image("UnityEngine.UnityWebRequestAudioModule");
        void* reqImg = Image("UnityEngine.UnityWebRequestModule");
        void* audioImg = Image("UnityEngine.AudioModule");
        void* coreImg = Image("UnityEngine.CoreModule");
        void* cMultimedia =
            audioReqImg ? classFromName(audioReqImg, "UnityEngine.Networking", "UnityWebRequestMultimedia")
                        : nullptr;
        void* cHandler =
            audioReqImg ? classFromName(audioReqImg, "UnityEngine.Networking", "DownloadHandlerAudioClip")
                        : nullptr;
        void* cRequest =
            reqImg ? classFromName(reqImg, "UnityEngine.Networking", "UnityWebRequest") : nullptr;
        void* cSource = audioImg ? classFromName(audioImg, "UnityEngine", "AudioSource") : nullptr;
        void* cClip = audioImg ? classFromName(audioImg, "UnityEngine", "AudioClip") : nullptr;

        mGetAudioClip = Method(cMultimedia, "GetAudioClip", 2);
        // 2026 AudioModule: DownloadHandlerAudioClip no longer exposes set_streamAudio
        // (stripped); AudioSource also drives clips through resource (AudioClip :
        // AudioResource). Both are optional: stream when set_streamAudio exists,
        // otherwise download the full station MP3 first and play it as a normal clip.
        mHandlerSetStream = Method(cHandler, "set_streamAudio", 1);
        mHandlerGetClip = Method(cHandler, "get_audioClip", 0);
        if (!mHandlerGetClip) {
            mHandlerGetClip = Method(cHandler, "GetContent", 0);
        }
        mReqGetHandler = Method(cRequest, "get_downloadHandler", 0);
        mReqSend = Method(cRequest, "SendWebRequest", 0);
        mReqIsDone = Method(cRequest, "get_isDone", 0);
        mReqResult = Method(cRequest, "get_result", 0);
        mReqDownloaded = Method(cRequest, "get_downloadedBytes", 0);
        mReqError = Method(cRequest, "get_error", 0);
        mReqDispose = Method(cRequest, "Dispose", 0);
        mReqSetTimeout = Method(cRequest, "set_timeout", 1); // optional
        mReqSetHeader = Method(cRequest, "SetRequestHeader", 2);
        void* cSettings = coreImg ? classFromName(coreImg, "UnityEngine", "AudioSettings") : nullptr;
        mSettingsDspTime = Method(cSettings, "get_dspTime", 0); // optional fallback to tick clock
        mSrcSetClip = Method(cSource, "set_resource", 1);
        if (!mSrcSetClip) {
            mSrcSetClip = Method(cSource, "set_clip", 1);
        }
        mSrcPlay = Method(cSource, "Play", 0);
        mSrcPlayOneShot = Method(cSource, "PlayOneShot", 2);
        mSrcStop = Method(cSource, "Stop", 0);
        mSrcGetLoop = Method(cSource, "get_loop", 0); // optional loop-state capture
        mSrcSetVolume = Method(cSource, "set_volume", 1);
        mSrcSetLoop = Method(cSource, "set_loop", 1);
        mSrcSetTime = Method(cSource, "set_time", 1);
        mSrcGetTime = Method(cSource, "get_time", 0);
        mSrcIsPlaying = Method(cSource, "get_isPlaying", 0);
        mSrcSetSpatialBlend = Method(cSource, "set_spatialBlend", 1);
        mSrcSetPlayOnAwake = Method(cSource, "set_playOnAwake", 1);
        mClipLength = Method(cClip, "get_length", 0);
        mSrcGetVolume = Method(cSource, "get_volume", 0);
        mSrcGetClip = Method(cSource, "get_resource", 0);
        if (!mSrcGetClip) {
            mSrcGetClip = Method(cSource, "get_clip", 0);
        }
        mDontDestroyOnLoad = Method(cObject, "DontDestroyOnLoad", 1);
        if (cSource && !tAudioSource) {
            tAudioSource = typeObject(classType(cSource));
        }
        if (!cObject && coreImg) {
            cObject = classFromName(coreImg, "UnityEngine", "Object");
            mDontDestroyOnLoad = Method(cObject, "DontDestroyOnLoad", 1);
        }

        // v1.1.57 optional extras: keep audio alive while unfocused, and be able
        // to pause the native Radio component so its auto-advance cannot hijack
        // our 60 s parts. All optional; missing members just log.
        if (coreImg) {
            void* cBehaviour = classFromName(coreImg, "UnityEngine", "Behaviour");
            mSetEnabled = Method(cBehaviour, "set_enabled", 1);
            mGetEnabled = Method(cBehaviour, "get_enabled", 0);
            void* cApp = classFromName(coreImg, "UnityEngine", "Application");
            mAppSetRunInBackground = Method(cApp, "set_runInBackground", 1);
        }
        if (audioImg) {
            void* cListener = classFromName(audioImg, "UnityEngine", "AudioListener");
            mListenerSetPause = Method(cListener, "set_pause", 1);
            mListenerGetPause = Method(cListener, "get_pause", 0);
        }
        struct Need {
            const char* name;
            void* method;
        };
        // v1.1.61: only the handful of members the playback path cannot run
        // without are mandatory. Everything else is optional (guarded at each
        // call site), so one stripped convenience method can no longer latch
        // radio off for the whole session.
        const Need needs[] = {
            {"UnityWebRequestMultimedia.GetAudioClip", mGetAudioClip},
            {"DownloadHandlerAudioClip.get_audioClip", mHandlerGetClip},
            {"UnityWebRequest.get_downloadHandler", mReqGetHandler},
            {"UnityWebRequest.SendWebRequest", mReqSend},
            {"UnityWebRequest.get_isDone", mReqIsDone},
            {"UnityWebRequest.get_result", mReqResult},
            {"AudioSource.set_clip", mSrcSetClip},
            {"AudioSource.Play", mSrcPlay},
            {"AudioSource.set_volume", mSrcSetVolume},
        };
        Log("[Radio] optional members: setHeader=%d dispose=%d downloaded=%d error=%d "
            "stop=%d playOneShot=%d isPlaying=%d clipLength=%d getVolume=%d getClip=%d "
            "setLoop=%d getLoop=%d timeout=%d",
            !!mReqSetHeader, !!mReqDispose, !!mReqDownloaded, !!mReqError, !!mSrcStop,
            !!mSrcPlayOneShot, !!mSrcIsPlaying, !!mClipLength, !!mSrcGetVolume, !!mSrcGetClip,
            !!mSrcSetLoop, !!mSrcGetLoop, !!mReqSetTimeout);
        int missing = 0;
        for (const Need& need : needs) {
            if (!need.method) {
                Log("[Radio] resolve missing: %s", need.name);
                ++missing;
            }
        }
        if (missing) {
            Log("[Radio] resolve failed (%d missing, images audioReq=%d req=%d audio=%d); "
                "radio stays off",
                missing, !!audioReqImg, !!reqImg, !!audioImg);
            resolveFailed = true;
            return false;
        }
        audioResolved = true;
        Log("[Radio] audio APIs resolved (timeout setter %s, range header %s, dspTime %s, playOneShot %s -> chunked 60s ranges)",
            mReqSetTimeout ? "present" : "absent, optional", mReqSetHeader ? "present" : "absent",
            mSettingsDspTime ? "present" : "absent, tick fallback", mSrcPlayOneShot ? "present" : "absent");
        Log("[Radio] extras resolved (set_enabled %s, runInBackground %s, listenerPause %s)",
            mSetEnabled ? "yes" : "no", mAppSetRunInBackground ? "yes" : "no",
            mListenerSetPause ? "yes" : "no");
        return true;
    }

    // ---- host ------------------------------------------------------------------
    // No "new GameObject" pattern exists in the patch, so clone one of our
    // own option objects, strip it, detach it, root it with
    // DontDestroyOnLoad (survives scene changes; clip roots via
    // source.clip) and add the AudioSource. The request pointer is held
    // raw like every other managed pointer in this patch -- GC rooting of
    // an in-flight UnityWebRequest from native code is unproven and is a
    // named duo-proof risk; il2cpp_gchandle slots are unverified, so no
    // guessed slot is used here.
    // Native prop owns the AudioSource (spatial, native volume/pause).
    // No cloned host/card needed. source/activeRadio set by NativeScan
    // detection before StartStation is called.
    static bool MakeHost() {
        return source && Alive(source) && activeRadio && Alive(activeRadio);
    }
    static void KeepBackgroundAudio();
    static void Pump();
    // v1.1.67: Win32 background pump (main thread message loop keeps running when the
    // game window loses focus). Installed lazily once the Unity window exists.
    static LRESULT CALLBACK RadioWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    static BOOL CALLBACK FindRadioWindow(HWND hwnd, LPARAM lp) {
        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (pid != GetCurrentProcessId()) return TRUE;
        wchar_t cls[128] = {};
        GetClassNameW(hwnd, cls, 127);
        if (wcscmp(cls, L"UnityWndClass") == 0) {
            *reinterpret_cast<HWND*>(lp) = hwnd;
            return FALSE;
        }
        return TRUE;
    }
    // v1.1.68: raise the Windows timer resolution only while a station is
    // actually playing (was raised for the whole process from startup, which
    // costs CPU/battery on low-end laptops).
    static void SetTimerPeriod(bool high) {
        if (high == timerPeriodRaised) return;
        HMODULE winmm = LoadLibraryW(L"winmm.dll");
        if (!winmm) return;
        typedef UINT (WINAPI *TimePeriodFn)(UINT);
        if (high) {
            auto fn = reinterpret_cast<TimePeriodFn>(GetProcAddress(winmm, "timeBeginPeriod"));
            if (fn && fn(1) == 0) timerPeriodRaised = true;
        } else {
            auto fn = reinterpret_cast<TimePeriodFn>(GetProcAddress(winmm, "timeEndPeriod"));
            if (fn) fn(1);
            timerPeriodRaised = false;
        }
    }
    static void EnsureBackgroundPump() {
        if (bgOldWndProc) return;
        static ULONGLONG lastTry = 0;
        ULONGLONG t = GetTickCount64();
        if (lastTry && t - lastTry < 2000) return; // retry the window search at most every 2 s
        lastTry = t;
        HWND found = nullptr;
        EnumWindows(FindRadioWindow, reinterpret_cast<LPARAM>(&found));
        if (!found) return;
        bgTimerHwnd = found;
        bgOldWndProc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(
            found, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(RadioWndProc)));
        if (!bgOldWndProc) {
            bgTimerHwnd = nullptr;
            return;
        }
        bgTimerId = 0x52444631;
        SetTimer(found, bgTimerId, 50, nullptr);
        Log("[Radio] background pump timer installed on game window");
    }
    static LRESULT CALLBACK RadioWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
        if (msg == WM_TIMER && wp == bgTimerId) {
            if (enabled) {
                // v1.1.68: pump in the background even when idle. Scanning and
                // station extension must not depend on the game window having
                // focus (VR/laptops/alt-tabbed clients previously never saw the
                // stations until they focused and waited).
                if (state != Idle || currentPick > 0) {
                    KeepBackgroundAudio();
                }
                bgTick = true;
                Pump();
                bgTick = false;
            }
            return 0;
        }
        return CallWindowProcW(bgOldWndProc, hwnd, msg, wp, lp);
    }
    // v1.1.57: keep the game/audio running while minimized or unfocused.
    static void KeepBackgroundAudio() {
        static ULONGLONG lastBgTick = 0;
        ULONGLONG nowBg = GetTickCount64();
        if (lastBgTick && nowBg - lastBgTick < 1000) {
            return;
        }
        lastBgTick = nowBg;
        if (mAppSetRunInBackground) {
            bool on = true;
            Call(mAppSetRunInBackground, nullptr, {&on});
        }
        if (mListenerSetPause) {
            bool noPause = false;
            Call(mListenerSetPause, nullptr, {&noPause});
        }
        if (!bgAudioLogged) {
            bgAudioLogged = true;
            Log("[Radio] background audio enabled (runInBackground=%s listenerPause=%s)",
                mAppSetRunInBackground ? "yes" : "no", mListenerSetPause ? "yes" : "no");
        }
        SetTimerPeriod(true);
    }
    static void SetNativeRadioEnabled(bool on) {
        // v1.1.62: disable the native Radio component while a Flux station is
        // active so its Update cannot auto-advance the prop's own playlist when
        // our buffering stops the AudioSource (that walked 42..50 and dropped
        // back onto native OST tracks). v1.1.58 reverted this thinking it
        // silenced the prop, but the real cause was ResolveAudio failing on
        // optional bindings (fixed in v1.1.61). RadioScreen still calls methods
        // on a disabled Behaviour, so Next/Prev and GetNowPlayingString work.
        if (!activeRadio || !Alive(activeRadio)) {
            return;
        }
        if (!mSetEnabled) {
            static bool warned = false;
            if (!warned) {
                warned = true;
                Log("[Radio] native Radio set_enabled unavailable; relying on volume guard");
            }
            nativeRadioDisabled = false;
            return;
        }
        bool v = on;
        Call(mSetEnabled, activeRadio, {&v});
        nativeRadioDisabled = !on;
    }
    static void MuteSourceNow() {
        if (source && Alive(source) && mSrcSetVolume) {
            float zero = 0.f;
            Call(mSrcSetVolume, source, {&zero});
        }
    }

    // ---- stop / start ------------------------------------------------------------
    static void StopCurrentUnsafe(bool restoreVolume) {
        if (source && Alive(source)) {
            if (mSrcStop) {
                Call(mSrcStop, source, {}); // stops main clip and any PlayOneShot chunk
            }
            if (mSrcSetClip) {
                Call(mSrcSetClip, source, {nullptr}); // release the audio clip
            }
            if (restoreVolume) {
                if (mSrcSetVolume) {
                    // If the prop's original volume was never captured, restore
                    // a sane audible value instead of leaving the 0 we set while
                    // buffering.
                    float v = nativeVol >= 0.f ? nativeVol : 1.f;
                    Call(mSrcSetVolume, source, {&v}); // undo buffering duck/override
                }
                if (nativeLoopSaved && mSrcSetLoop) {
                    bool on = nativeLoopWasOn;
                    Call(mSrcSetLoop, source, {&on});
                }
            }
        }
        if (restoreVolume) {
            nativeVol = -1.f;
            nativeLoopSaved = false;
            SetTimerPeriod(false);
        }
        if (request && mReqDispose) {
            Call(mReqDispose, request, {});
        }
        if (prefetchReq && mReqDispose) {
            Call(mReqDispose, prefetchReq, {});
        }
        if (retireReq && mReqDispose) {
            Call(mReqDispose, retireReq, {});
        }
        if (specReq && mReqDispose) {
            Call(mReqDispose, specReq, {});
        }
        specReq = nullptr;
        specPick = 0;
        keepPlayingWhileBuffering = false;
        prevPick = 0;
        request = nullptr;
        prefetchReq = nullptr;
        retireReq = nullptr;
        clip = nullptr;
        ownedSourceClip = nullptr;
        prefetchClip = nullptr;
        prefetchReady = false;
        prefetchPart = -1;
        requestPart = -1;
        partIndex = 0;
        prefetchClipLen = 0.0;
        curClipLen = 0.0;
        paused = false;
        pauseAtDsp = 0.0;
        pausedAtTick = 0;
        prefetchStartTick = 0;
        prefetchLastBytes = 0;
        prefetchProgressTick = 0;
        requestLastBytes = 0;
        requestProgressTick = 0;
        partStartDsp = 0.0;
        retireAtDsp = 0.0;
        nextPrefetchAtTick = 0;
        state = Idle;
        sawPlaying = false;
        waitForWrap = false;
        retryAtTick = 0;
    }
    static void StopCurrent(bool restoreVolume = true) {
        __try {
            StopCurrentUnsafe(restoreVolume);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            request = nullptr;
            prefetchReq = nullptr;
            retireReq = nullptr;
            clip = nullptr;
            prefetchClip = nullptr;
            prefetchReady = false;
            state = Idle;
            retryAtTick = 0;
            if (restoreVolume) {
                nativeVol = -1.f;
                nativeLoopSaved = false;
            }
            Log("[Radio] stop faulted; pointers dropped");
        }
    }
    static void GoOff(const char* why) {
        StopCurrent(true);
        SetNativeRadioEnabled(true);
        pendingNativeTrack = 0;
        pendingNativeSince = 0;
        pendingNativeInst = nullptr;
        appliedNativeTrack = 0;
        radioPendingTrack = 0;
        radioPendingPick = -1;
        nativeStationSeen = 0;
        currentPick = 0;
        RefreshSelection();
        TitleForState();
        Log("[Radio] off (%s)", why);
    }

    // ---- local radio pack (v88: part files, never whole-file) --------------------
    // The launcher stores the 9 full mixes in <game dir>/Radio/<id>-<slug>.mp3.
    // v1.1.72 played that file as ONE AudioClip: with streamAudio stripped,
    // Unity decoded the whole 27-44 min mix (~576-929 MB float PCM) on every
    // switch, freezing the game 5-10 s. v88 extracts only the needed 15 s
    // part's byte range to a disk-cache part file and plays that; network
    // Range streaming stays the fallback without the pack / on IO failure.
    static bool radioLocalReady[10] = {};
    static const wchar_t* kLocalRadioNames[9] = {
        L"42-flux-fm.mp3", L"43-neon-fm.mp3", L"44-f-rock.mp3",
        L"45-lobby-classics.mp3", L"46-velvet-fm.mp3", L"47-strobe-fm.mp3",
        L"48-perreo-fm.mp3", L"49-rimo-ctrl-fm.mp3", L"50-north-pole-fm.mp3",
    };
    static const uint64_t kLocalRadioSizes[9] = {
        23844362ull, 24041848ull, 24036832ull, 23846243ull, 21702426ull,
        19593090ull, 21542556ull, 21733146ull, 31592385ull,
    };
    static std::wstring RadioGameDir() {
        wchar_t path[MAX_PATH]{};
        HMODULE module = nullptr;
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                    GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                reinterpret_cast<LPCWSTR>(&RadioGameDir), &module)) {
            return L"";
        }
        DWORD n = GetModuleFileNameW(module, path, MAX_PATH);
        if (!n || n >= MAX_PATH) return L"";
        std::wstring result(path, n);
        size_t slash = result.find_last_of(L"\\/");
        return slash == std::wstring::npos ? L"" : result.substr(0, slash + 1);
    }
    static void MaybePreExtractFirstParts(); // defined below
    static std::wstring LocalPackPath(int i); // defined below (game dir, then cache)
    // v1.1.93: set by the background pack downloader when a full mix lands in
    // the cache, so the next part request rescans at once instead of waiting.
    static volatile LONG packJustReady = 0;
    static void ScanLocalRadioFiles() {
        static ULONGLONG lastScan = 0;
        ULONGLONG now = GetTickCount64();
        bool forced = InterlockedExchange(&packJustReady, 0) != 0;
        if (!forced && lastScan && now - lastScan < 10000) return;
        lastScan = now;
        for (int i = 0; i < 9; i++) {
            radioLocalReady[i + 1] = !LocalPackPath(i).empty();
        }
        MaybePreExtractFirstParts();
    }
    static bool IsLocalStation(const Station& s) {
        return s.id >= 42 && s.id <= 50 && radioLocalReady[s.id - 41];
    }
    static int StationPartCount(const Station& s) {
        return s.parts; // v88: local stations chunk exactly like network ones
    }
    static std::string LocalFileUrlForPath(const std::wstring& path) {
        char utf8[1024]{};
        int n = WideCharToMultiByte(CP_UTF8, 0, path.c_str(), -1, utf8, sizeof(utf8), nullptr, nullptr);
        if (n <= 0) return std::string();
        std::string url = "file:///";
        static const char* hex = "0123456789ABCDEF";
        for (int i = 0; utf8[i]; i++) {
            unsigned char c = (unsigned char)utf8[i];
            if (c == '\\') { url.push_back('/'); continue; }
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                c == '/' || c == ':' || c == '-' || c == '_' || c == '.' || c == '~') {
                url.push_back(char(c));
            } else {
                url.push_back('%');
                url.push_back(hex[c >> 4]);
                url.push_back(hex[c & 15]);
            }
        }
        return url;
    }


    // v88-local-part-begin
    static std::wstring RadioCacheDir() {
        wchar_t base[MAX_PATH]{};
        DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", base, MAX_PATH);
        std::wstring dir;
        if (n && n < MAX_PATH) {
            dir = std::wstring(base) + L"\\FluxRec";
            CreateDirectoryW(dir.c_str(), nullptr);
            dir += L"\\radio-cache";
        } else {
            dir = RadioGameDir() + L"Radio\\cache";
        }
        CreateDirectoryW(dir.c_str(), nullptr);
        DWORD attr = GetFileAttributesW(dir.c_str());
        return (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) ? dir
                                                                                      : L"";
    }
    static bool FileSizeIs(const std::wstring& path, uint64_t want) {
        WIN32_FILE_ATTRIBUTE_DATA fa{};
        if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fa) ||
            (fa.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
            return false;
        }
        return ((uint64_t(fa.nFileSizeHigh) << 32) | uint64_t(fa.nFileSizeLow)) == want;
    }
    // v1.1.93: the full mix for station index i (0..8): the launcher's copy in
    // <game dir>\Radio\, else the copy the in-game downloader left in the cache.
    static std::wstring LocalPackPath(int i) {
        if (i < 0 || i >= 9) return L"";
        std::wstring game = RadioGameDir();
        if (!game.empty()) {
            std::wstring p = game + L"Radio\\" + kLocalRadioNames[i];
            if (FileSizeIs(p, kLocalRadioSizes[i])) return p;
        }
        std::wstring dir = RadioCacheDir();
        if (!dir.empty()) {
            std::wstring p = dir + L"\\pack-" + kLocalRadioNames[i];
            if (FileSizeIs(p, kLocalRadioSizes[i])) return p;
        }
        return L"";
    }

    // ---- v1.1.93 background pack download ------------------------------------
    // Players without the launcher pack streamed every 15 s part as a fresh
    // GitHub Release Range request (302 to a signed CDN URL each time): any slow
    // redirect or dropped request meant an underrun -> stutter, and repeated
    // failures left the radio stopped. Now the first pick of a station also
    // downloads that station's full mix once, off the main thread, into
    // %LOCALAPPDATA%\FluxRec\radio-cache\pack-<name> (resumable .dl file, size
    // verified, atomic rename). From then on every part is a local cache read.
    // One download at a time; 4 attempts per station per session with backoff.
    static volatile LONG packDlBusy = 0;
    static volatile LONG packDlAttempts[9] = {};
    static volatile LONG packDlWant = -1;
    static bool PackHttpGet(const wchar_t* url, const std::wstring& dl, uint64_t want) {
        URL_COMPONENTS uc{};
        uc.dwStructSize = sizeof(uc);
        wchar_t host[256]{}, path[1024]{};
        uc.lpszHostName = host;
        uc.dwHostNameLength = 255;
        uc.lpszUrlPath = path;
        uc.dwUrlPathLength = 1023;
        if (!WinHttpCrackUrl(url, 0, 0, &uc)) return false;
        uint64_t have = 0;
        {
            WIN32_FILE_ATTRIBUTE_DATA fa{};
            if (GetFileAttributesExW(dl.c_str(), GetFileExInfoStandard, &fa)) {
                have = (uint64_t(fa.nFileSizeHigh) << 32) | uint64_t(fa.nFileSizeLow);
                if (have >= want) {
                    DeleteFileW(dl.c_str());
                    have = 0;
                }
            }
        }
        HINTERNET ses = WinHttpOpen(L"FluxRec-Radio", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr,
                                    nullptr, 0);
        if (!ses) return false;
        WinHttpSetTimeouts(ses, 10000, 15000, 15000, 30000);
        HINTERNET con = WinHttpConnect(ses, host, uc.nPort, 0);
        HINTERNET req = con ? WinHttpOpenRequest(con, L"GET", path, nullptr, nullptr, nullptr,
                                                 WINHTTP_FLAG_SECURE)
                            : nullptr;
        bool ok = false;
        if (req) {
            wchar_t range[64]{};
            if (have) swprintf_s(range, L"Range: bytes=%llu-\r\n", (unsigned long long)have);
            if (WinHttpSendRequest(req, have ? range : WINHTTP_NO_ADDITIONAL_HEADERS,
                                   have ? (DWORD)-1L : 0, nullptr, 0, 0, 0) &&
                WinHttpReceiveResponse(req, nullptr)) {
                DWORD status = 0, sz = sizeof(status);
                WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                    nullptr, &status, &sz, nullptr);
                if (status == 200) have = 0; // server ignored Range: start over
                if (status == 200 || (status == 206 && have)) {
                    HANDLE out = CreateFileW(dl.c_str(), GENERIC_WRITE, 0, nullptr,
                                             have ? OPEN_ALWAYS : CREATE_ALWAYS,
                                             FILE_ATTRIBUTE_NORMAL, nullptr);
                    if (out != INVALID_HANDLE_VALUE) {
                        LARGE_INTEGER end{};
                        SetFilePointerEx(out, end, nullptr, FILE_END);
                        std::vector<char> buf(64 * 1024);
                        bool wok = true;
                        for (;;) {
                            DWORD got = 0;
                            if (!WinHttpReadData(req, buf.data(), (DWORD)buf.size(), &got)) {
                                wok = false;
                                break;
                            }
                            if (got == 0) break;
                            DWORD wrote = 0;
                            if (!WriteFile(out, buf.data(), got, &wrote, nullptr) || wrote != got) {
                                wok = false;
                                break;
                            }
                            have += got;
                            if (have > want) {
                                wok = false;
                                break;
                            }
                        }
                        FlushFileBuffers(out);
                        CloseHandle(out);
                        ok = wok && have == want;
                    }
                }
            }
            WinHttpCloseHandle(req);
        }
        if (con) WinHttpCloseHandle(con);
        WinHttpCloseHandle(ses);
        return ok;
    }
    static const char* StationUrlForIndex(int i) {
        return (i >= 0 && i < kStationCount) ? kStations[i].url : nullptr;
    }
    static DWORD WINAPI PackDownloadThread(LPVOID) {
        for (;;) {
            LONG i = InterlockedExchange(&packDlWant, -1);
            if (i < 0 || i >= 9) break;
            if (!LocalPackPath(i).empty()) continue;
            std::wstring dir = RadioCacheDir();
            const char* u8 = StationUrlForIndex(i);
            if (dir.empty() || !u8) continue;
            wchar_t url[512]{};
            MultiByteToWideChar(CP_UTF8, 0, u8, -1, url, 511);
            std::wstring final_ = dir + L"\\pack-" + kLocalRadioNames[i];
            std::wstring dl = final_ + L".dl";
            bool ok = false;
            while (!ok && InterlockedIncrement(&packDlAttempts[i]) <= 4) {
                ok = PackHttpGet(url, dl, kLocalRadioSizes[i]);
                if (!ok) Sleep(3000u * DWORD(packDlAttempts[i]));
            }
            if (ok && MoveFileExW(dl.c_str(), final_.c_str(),
                                  MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) &&
                FileSizeIs(final_, kLocalRadioSizes[i])) {
                InterlockedExchange(&packJustReady, 1);
                Log("[Radio] v1.1.93 full mix %d cached locally; switching to local parts", 42 + i);
            } else {
                Log("[Radio] v1.1.93 full mix %d download failed; streaming parts", 42 + i);
            }
        }
        InterlockedExchange(&packDlBusy, 0);
        // A pick made while we were exiting: pick it up.
        if (packDlWant >= 0 && InterlockedCompareExchange(&packDlBusy, 1, 0) == 0) {
            HANDLE h = CreateThread(nullptr, 0, PackDownloadThread, nullptr, 0, nullptr);
            if (h) CloseHandle(h); else InterlockedExchange(&packDlBusy, 0);
        }
        return 0;
    }
    static void RequestPackDownload(int stationId) {
        int i = stationId - 42;
        if (i < 0 || i >= 9 || radioLocalReady[i + 1] || packDlAttempts[i] >= 4) return;
        InterlockedExchange(&packDlWant, i);
        if (InterlockedCompareExchange(&packDlBusy, 1, 0) != 0) return; // running thread takes it
        HANDLE h = CreateThread(nullptr, 0, PackDownloadThread, nullptr, 0, nullptr);
        if (h) {
            CloseHandle(h);
            Log("[Radio] v1.1.93 downloading full mix %d in background", stationId);
        } else {
            InterlockedExchange(&packDlBusy, 0);
        }
    }
    // Extract one 15 s part (<=180,245 bytes) from the local full mix into the
    // disk cache. Cache name carries version+offset+length, so a pack update
    // can never serve stale audio. Atomic temp+rename; a size-valid cache hit
    // does zero IO. Pure Win32: safe on the pre-extract worker thread.
    static bool EnsureLocalPartFile(const Station& s, int part, std::wstring& outPath) {
        if (part < 0 || part >= s.parts || s.id < 42 || s.id > 50) {
            return false;
        }
        const uint32_t start = s.bounds[part];
        const uint32_t len = s.bounds[part + 1] - start;
        std::wstring dir = RadioCacheDir();
        if (dir.empty()) {
            return false;
        }
        wchar_t name[128]{};
        swprintf_s(name, L"v88-%d-%03d-%u-%u.mp3", s.id, part, start, len);
        outPath = dir + L"\\" + name;
        if (FileSizeIs(outPath, len)) {
            return true;
        }
        std::wstring src = LocalPackPath(s.id - 42);
        if (src.empty()) {
            return false;
        }
        HANDLE in = CreateFileW(src.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (in == INVALID_HANDLE_VALUE) {
            return false;
        }
        LARGE_INTEGER pos{};
        pos.QuadPart = start;
        std::vector<char> buf(len);
        DWORD got = 0;
        bool readOk = SetFilePointerEx(in, pos, nullptr, FILE_BEGIN) != FALSE;
        while (readOk && got < len) {
            DWORD chunk = 0;
            readOk = ReadFile(in, buf.data() + got, len - got, &chunk, nullptr) && chunk > 0;
            got += chunk;
        }
        CloseHandle(in);
        if (!readOk || got != len) {
            return false;
        }
        wchar_t tmpName[192]{};
        swprintf_s(tmpName, L"%s.tmp-%lu-%lu", name, GetCurrentProcessId(),
                   GetCurrentThreadId());
        std::wstring tmp = dir + L"\\" + tmpName;
        HANDLE out = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                 FILE_ATTRIBUTE_NORMAL, nullptr);
        if (out == INVALID_HANDLE_VALUE) {
            return false;
        }
        DWORD wrote = 0;
        bool writeOk = true;
        while (writeOk && wrote < len) {
            DWORD chunk = 0;
            writeOk = WriteFile(out, buf.data() + wrote, len - wrote, &chunk, nullptr) &&
                      chunk > 0;
            wrote += chunk;
        }
        if (writeOk) {
            FlushFileBuffers(out);
        }
        CloseHandle(out);
        if (!writeOk || wrote != len) {
            DeleteFileW(tmp.c_str());
            return false;
        }
        if (MoveFileExW(tmp.c_str(), outPath.c_str(),
                        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            return true;
        }
        DeleteFileW(tmp.c_str());
        return FileSizeIs(outPath, len); // worker/main race: other writer won
    }
    // Pre-extract part 1+2 of every local station once, off the main thread,
    // so the first switch to any station is a cache hit + 15 s decode only.
    static volatile LONG preExtractStarted = 0;
    static DWORD WINAPI PreExtractThread(void*) {
        for (int i = 0; i < kStationCount; ++i) {
            if (!radioLocalReady[i + 1]) {
                continue;
            }
            for (int part = 0; part < 2 && part < kStations[i].parts; ++part) {
                std::wstring path;
                EnsureLocalPartFile(kStations[i], part, path);
            }
        }
        return 0;
    }
    static void MaybePreExtractFirstParts() {
        bool any = false;
        for (int i = 0; i < kStationCount; ++i) {
            any = any || radioLocalReady[i + 1];
        }
        if (!any || InterlockedCompareExchange(&preExtractStarted, 1, 0) != 0) {
            return;
        }
        HANDLE h = CreateThread(nullptr, 0, PreExtractThread, nullptr, 0, nullptr);
        if (h) {
            CloseHandle(h);
            Log("[Radio] v88 pre-extracting local part 1+2 for all stations (background)");
        } else {
            InterlockedExchange(&preExtractStarted, 0); // on-demand extraction still works
        }
    }
    // v88-local-part-end

    // Build a request for one 15 s frame-aligned MP3 part: a local cache
    // part file, or an HTTP Range the server answers 206 with exactly
    // those bytes. No whole-mix download/decode ever happens.
    static void* CreatePartRequest(const Station& s, int part, char* rangeOut, int cap) {
        if (part < 0 || part >= StationPartCount(s)) {
            return nullptr;
        }
        ScanLocalRadioFiles(); // throttled; immediate after a pack download lands
        if (!IsLocalStation(s)) {
            RequestPackDownload(s.id);
        }
        if (IsLocalStation(s)) {
            std::wstring partPath;
            if (!EnsureLocalPartFile(s, part, partPath)) {
                Log("[Radio] v88 local part extract failed id=%d part=%d; using stream", s.id,
                    part + 1);
                // fall through to the network Range request below
            } else {
            sprintf_s(rangeOut, size_t(cap), "local-part-%d", part + 1);
            std::string url = LocalFileUrlForPath(partPath);
            int32_t mpeg = 13;
            bool ok = false;
            void* req = url.empty() ? nullptr : Call(mGetAudioClip, nullptr, {Str(url.c_str()), &mpeg}, &ok);
            void* handler = (ok && req) ? Call(mReqGetHandler, req, {}) : nullptr;
            const char* handlerClass = handler ? ClassName(objectClass(handler)) : "";
            if (ok && req && handler && strcmp(handlerClass, "DownloadHandlerAudioClip") == 0) {
                if (mReqSetTimeout) {
                    int32_t timeoutSec = 30;
                    Call(mReqSetTimeout, req, {&timeoutSec});
                }
                Call(mReqSend, req, {});
                if (!UiRuntime::Remember(req)) {
                    Log("[Radio] local request rooting unavailable; continuing unrooted");
                }
                Log("[Radio] playing local file %d/%d part=%d url=%s", s.id, kStationCount, part + 1,
                    url.c_str());
                return req;
            }
            if (req && mReqDispose) Call(mReqDispose, req, {});
            // Part-file playback could not start: stream this station instead.
            radioLocalReady[s.id - 41] = false;
            Log("[Radio] local part request failed id=%d ok=%d req=%d handler=%s; using stream",
                s.id, ok, !!req, handlerClass);
            }
        }
        const uint32_t start = s.bounds[part];
        const uint32_t end = s.bounds[part + 1];
        sprintf_s(rangeOut, size_t(cap), "bytes=%u-%u", start, end - 1);
        // Overload trap: GetAudioClip(string, AudioType) and
        // GetAudioClip(Uri, AudioType) are both 2-arg; verify handler class.
        int32_t mpeg = 13;
        bool ok = false;
        void* req = Call(mGetAudioClip, nullptr, {Str(s.url), &mpeg}, &ok);
        void* handler = (ok && req) ? Call(mReqGetHandler, req, {}) : nullptr;
        const char* handlerClass = handler ? ClassName(objectClass(handler)) : "";
        if (!ok || !req || !handler || strcmp(handlerClass, "DownloadHandlerAudioClip")) {
            Log("[Radio] GetAudioClip failed part=%d ok=%d req=%d handler=%s", part + 1, ok, !!req,
                handlerClass);
            if (req && mReqDispose) {
                Call(mReqDispose, req, {});
            }
            // v1.1.68: a failed request is transient (decode/OOM/network) - retry
            // instead of latching radio off for the rest of the session.
            return nullptr;
        }
        if (mReqSetHeader) {
            bool headerOk = false;
            Call(mReqSetHeader, req, {Str("Range"), Str(rangeOut)}, &headerOk);
            if (!headerOk) {
                Log("[Radio] SetRequestHeader(Range) failed part=%d; sending full request",
                    part + 1);
            }
        } else {
            Log("[Radio] SetRequestHeader missing; range header skipped part=%d", part + 1);
        }
        if (mReqSetTimeout) {
            int32_t timeoutSec = 60;
            Call(mReqSetTimeout, req, {&timeoutSec});
        }
        Call(mReqSend, req, {});
        if (!UiRuntime::Remember(req)) {
            Log("[Radio] request rooting unavailable; continuing unrooted");
        }
        return req;
    }

    static void QueuePrefetch(const Station& s, int nextPart) {
        if (prefetchReq || prefetchReady) {
            return;
        }
        char range[64];
        void* req = CreatePartRequest(s, nextPart, range, sizeof(range));
        if (!req) {
            nextPrefetchAtTick = GetTickCount64() + 5000;
            return;
        }
        prefetchReq = req;
        prefetchPart = nextPart;
        prefetchStartTick = GetTickCount64();
        prefetchLastBytes = 0;
        prefetchProgressTick = prefetchStartTick;
    }

    // v1.1.69: switch the state machine to buffering a specific 60 s part
    // (used to recover from an underrun or stuck AudioSource without leaving
    // the radio silent forever). Disposes any in-flight part requests.
    static bool BeginPartRequest(const Station& s, int part) {
        if (part < 0 || part >= StationPartCount(s)) return false;
        char range[64];
        void* req = CreatePartRequest(s, part, range, sizeof(range));
        if (!req) return false;
        if (request && mReqDispose) {
            Call(mReqDispose, request, {});
        }
        if (prefetchReq && mReqDispose) {
            Call(mReqDispose, prefetchReq, {});
        }
        request = req;
        prefetchReq = nullptr;
        prefetchPart = -1;
        prefetchStartTick = 0;
        prefetchLastBytes = 0;
        prefetchProgressTick = 0;
        prefetchReady = false;
        prefetchClip = nullptr;
        retireReq = nullptr;
        requestPart = part;
        partIndex = part;
        paused = false;
        pausedAtTick = 0;
        state = Buffering;
        bufferStartTick = GetTickCount64();
        requestLastBytes = 0;
        requestProgressTick = bufferStartTick;
        Log("[Radio] buffering part %d/%d (%s) range=%s", part + 1, StationPartCount(s), s.name, range);
        return true;
    }


    // v88: speculative part-1 load for the candidate station. Exactly one
    // exists at a time; a new candidate disposes the previous request, so
    // rapid Next/Prev cycling cannot pile up downloads/decodes.
    static void DisposeSpec() {
        if (specReq && mReqDispose) {
            Call(mReqDispose, specReq, {});
        }
        specReq = nullptr;
        specPick = 0;
    }
    static void StartSpeculative(int pick) {
        if (pick < 1 || pick > kStationCount || pick == currentPick) {
            DisposeSpec();
            return;
        }
        if (specReq && specPick == pick) {
            return;
        }
        DisposeSpec();
        if (!ResolveAudio()) {
            return;
        }
        ScanLocalRadioFiles();
        char range[64];
        void* req = CreatePartRequest(kStations[pick - 1], 0, range, sizeof(range));
        if (!req) {
            return;
        }
        specReq = req;
        specPick = pick;
        specStartTick = GetTickCount64();
        if (!pickStartTick) {
            pickStartTick = specStartTick;
        }
        Log("[Radio] v88 speculative part 1 for %s (%s)", kStations[pick - 1].name, range);
    }

    // Pump only, main thread. pick: 0 = Off, 1..9 = station.
    static void StartStation(int pick) {
        ++stationEpoch;
        Log("[Radio] StartStation pick=%d", pick);
        // v1.1.62: resolve + freeze the native Radio component BEFORE stopping
        // its AudioSource. The native Update auto-advances the prop playlist
        // whenever the source is not playing, so our buffer window or a retry
        // walked 42..50 and dropped back onto a native Rec Room OST song.
        bool resolved = false;
        if (pick >= 1 && pick <= kStationCount) {
            resolved = ResolveAudio();
            if (activeRadio && Alive(activeRadio)) {
                SetNativeRadioEnabled(false);
            }
            // Capture the prop's own volume BEFORE muting it. The old order
            // called MuteSourceNow() first, so the first pick captured 0 and
            // BeginInitialPlayback computed vol=0 (silent stream).
            if (source && Alive(source) && nativeVol < 0.f && mSrcGetVolume) {
                float captured = Unbox<float>(Call(mSrcGetVolume, source, {}), -1.f);
                if (captured > 0.001f && captured <= 1.f) {
                    nativeVol = captured;
                }
            }
        }
        // v88: adopt the speculative request for this pick (already loading
        // since the candidate was first seen); any other speculative dies.
        void* adoptedReq = nullptr;
        if (pick >= 1 && pick <= kStationCount && specReq && specPick == pick) {
            adoptedReq = specReq;
            specReq = nullptr;
            specPick = 0;
        } else {
            DisposeSpec();
        }
        if (!pickStartTick) {
            pickStartTick = GetTickCount64();
        }
        // v88 keep-playing: switching station-to-station never stops/mutes
        // the current station while the new part buffers; the clip swaps
        // in BeginInitialPlayback and the old request retires after it.
        bool keepPlaying = pick >= 1 && pick <= kStationCount && state == Playing && clip &&
                           source && Alive(source);
        keepPlayingWhileBuffering = keepPlaying;
        prevPick = keepPlaying ? currentPick : 0;
        if (keepPlaying) {
            if (prefetchReq && mReqDispose) {
                Call(mReqDispose, prefetchReq, {});
            }
            prefetchReq = nullptr;
            prefetchClip = nullptr;
            prefetchReady = false;
            prefetchPart = -1;
        } else {
            // Any station pick keeps the native placeholder muted until the
            // real station clip is ready; only pick 0 restores volume.
            StopCurrent(pick == 0);
            keepPlayingWhileBuffering = false;
        }
        currentPick = pick;
        retryAtTick = 0;
        if (pick == 0) {
            SetNativeRadioEnabled(true);
            pendingNativeTrack = 0;
            pendingNativeSince = 0;
            pendingNativeInst = nullptr;
            appliedNativeTrack = 0;
            radioPendingTrack = 0;
            nativeStationSeen = 0;
            pickStartTick = 0;
            RefreshSelection();
            TitleForState();
            Log("[Radio] pick Off");
            return;
        }
        if (pick < 1 || pick > kStationCount) {
            currentPick = 0;
            RefreshSelection();
            TitleForState();
            Log("[Radio] pick %d out of range; off", pick);
            return;
        }
        const Station& s = kStations[pick - 1];
        ScanLocalRadioFiles();
        // v1.1.57: keep playing unfocused; mute the placeholder native clip
        // NOW so failures stay silent instead of playing native OST tracks.
        KeepBackgroundAudio();
        if (!keepPlayingWhileBuffering) {
            MuteSourceNow();
            if (source && Alive(source) && mSrcSetVolume) {
                float zeroVol = 0.f;
                Call(mSrcSetVolume, source, {&zeroVol});
            }
        }
        if (!resolved || !MakeHost()) {
            if (adoptedReq && mReqDispose) {
                Call(mReqDispose, adoptedReq, {});
            }
            if (keepPlayingWhileBuffering && prevPick >= 1) {
                currentPick = prevPick; // old station keeps playing, managed
                keepPlayingWhileBuffering = false;
            }
            if (!resolveFailed) {
                retryAtTick = GetTickCount64() + 5000;
            }
            RefreshSelection();
            TitleForState();
            return;
        }
        char range[64];
        sprintf_s(range, "speculative");
        void* req = adoptedReq ? adoptedReq : CreatePartRequest(s, 0, range, sizeof(range));
        if (!req) {
            // Old station (if any) keeps playing; retry the new pick shortly.
            retryAtTick = GetTickCount64() + 3000;
            RefreshSelection();
            TitleForState();
            return;
        }
        if (keepPlayingWhileBuffering && request && request != req) {
            if (retireReq && mReqDispose) {
                Call(mReqDispose, retireReq, {});
            }
            retireReq = request; // old station, retired 2 s after the swap
            retireAtDsp = DspNow() + 2.0;
        }
        request = req;
        requestPart = 0;
        partIndex = 0;
        state = Buffering;
        bufferStartTick = GetTickCount64();
        requestLastBytes = 0;
        requestProgressTick = bufferStartTick;
        RefreshSelection();
        TitleForState();
        Log("[Radio] pick %d %s parts=%d first=%s url=%s", s.id, s.name, StationPartCount(s),
            range, s.url);
    }

    static void BeginInitialPlayback(const Station& s, ULONGLONG now) {
        void* handler = request ? Call(mReqGetHandler, request, {}) : nullptr;
        void* c = handler ? Call(mHandlerGetClip, handler, {}) : nullptr;
        if (!c) {
            Log("[Radio] audio clip null for part 1/%d; retrying", StationPartCount(s));
            if (keepPlayingWhileBuffering) {
                if (request && mReqDispose) {
                    Call(mReqDispose, request, {});
                }
                request = nullptr;
                keepPlayingWhileBuffering = false;
                state = Idle; // old clip keeps playing unmanaged until retry
            } else {
                StopCurrent(false);
            }
            retryAtTick = now + 2000;
            return;
        }
        clip = c;
        float len = mClipLength ? Unbox<float>(Call(mClipLength, clip, {}), 0.f) : 0.f;
        curClipLen = double(len > 0.f ? len : 60.0);
        float vol = 0.f;
        if (source && Alive(source)) {
            if (!nativeLoopSaved) {
                if (mSrcGetLoop) {
                    nativeLoopWasOn = Unbox<bool>(Call(mSrcGetLoop, source, {}), false);
                    nativeLoopSaved = true;
                }
                bool noLoop = false; // v88: parts loop via next-part prefetch
                if (mSrcSetLoop) {
                    Call(mSrcSetLoop, source, {&noLoop});
                }
            }
            float base = nativeVol >= 0.f ? nativeVol : userVol;
            vol = (std::max)(0.f, (std::min)(1.f, base * powf(10.f, s.gainDb / 20.f) * kVolumeBump));
            Call(mSrcSetClip, source, {clip});
            ownedSourceClip = clip;
            Call(mSrcSetVolume, source, {&vol});
            if (mSrcPlay) {
                Call(mSrcPlay, source, {});
            }
        }
        partStartDsp = DspNow();
        playingSinceTick = now;
        lastSoundTick = now;
        paused = false;
        state = Playing;
        partIndex = requestPart;
        nextPrefetchAtTick = 0;
        TitleForState();
        keepPlayingWhileBuffering = false;
        Log("[Radio] playing %d %s at 0.0 part=1/%d len=%.1f vol=%.3f local=%d switch_ms=%llu",
            s.id, s.name, StationPartCount(s), curClipLen, vol, IsLocalStation(s) ? 1 : 0,
            (unsigned long long)(pickStartTick ? now - pickStartTick : 0));
        pickStartTick = 0;
    }

    static bool ResolveCardHelpers(); // defined below (card section)
    // ---- native Radio prop: probe + array extension + detection -------------
    // Fail-closed: mutation only if RecRoom.Radio resolves, tracks field
    // exists, array length is exactly 41 and first/last friendly names are
    // the native Sport Funk / Homestead Varmint. Anything else = log only.
    static void WriteField(void* obj, int32_t off, void* val) {
        void** f = &At<void*>(obj, off);
        *f = val;
        if (writeBarrier) {
            writeBarrier(f, val);
        }
    }
    static void TrackNameAscii(void* track, char* buf, int cap) {
        buf[0] = 0;
        if (track && fFriendly >= 0) {
            NameAscii(At<void*>(track, fFriendly), buf, cap);
        }
    }
    static void LogClassMethods(const char* label, void* klass) {
        if (!klass) {
            Log("[Radio] probe %s class=null", label);
            return;
        }
        Log("[Radio] probe %s class=%s ns=%s", label, ClassName(klass), ClassNs(klass));
        void* it = nullptr;
        int n = 0;
        while (void* m = classMethods(klass, &it)) {
            if (++n <= 120) {
                Log("[Radio] probe %s method %s/%u", label, methodName(m), methodParamCount(m));
            }
        }
        Log("[Radio] probe %s methods total=%d", label, n);
    }
    static bool ResolveNativeHelpers() {
        // Minimal helper set for the NATIVE radio path ONLY. Deliberately
        // does NOT call ResolveCardHelpers(): that resolver is all-or-nothing
        // for the Settings card (uGUI/TMP fields+methods) and latched
        // cardHelpersFailed on any single miss, which killed native
        // extension before it could scan (v1.1.51/v1.1.52 stayed 41/41).
        if (mFindObjects && mClone && mGetName && mSetName && fCachedPtr >= 0) {
            return true;
        }
        void* core = Image("UnityEngine.CoreModule");
        if (!core) {
            return false; // retry next scan; Unity core image not up yet
        }
        if (!cObject) {
            cObject = classFromName(core, "UnityEngine", "Object");
        }
        if (!cObject) {
            return false;
        }
        if (fCachedPtr < 0) {
            fCachedPtr = FieldOffset(cObject, "m_CachedPtr");
        }
        if (!mFindObjects) {
            mFindObjects = Method(cObject, "FindObjectsOfType", 2);
        }
        if (!mClone) {
            mClone = Method(cObject, "Internal_CloneSingle", 1);
        }
        if (!mGetName) {
            mGetName = Method(cObject, "get_name", 0);
        }
        if (!mSetName) {
            mSetName = Method(cObject, "set_name", 1);
        }
        bool ok = mFindObjects && mClone && mGetName && mSetName && fCachedPtr >= 0;
        static bool warned = false;
        if (!ok && !warned) {
            warned = true;
            Log("[Radio] native helper probe: find=%d clone=%d getName=%d setName=%d cachedPtr=%d (retrying "
                "each scan)",
                !!mFindObjects, !!mClone, !!mGetName, !!mSetName, fCachedPtr);
        }
        return ok;
    }
    static bool ResolveNative() {
        if (nativeResolved) {
            return true;
        }
        if (!ResolveNativeHelpers()) {
            return false; // native-only helpers; the card helper gate must not block radio
        }
        void* app = Image("Assembly-CSharp");
        if (!app) {
            static bool appWarned = false;
            if (!appWarned) {
                appWarned = true;
                Log("[Radio] native probe: Assembly-CSharp image not ready; will keep retrying");
            }
            return false; // retry next scan; game assembly may load late
        }
        cRadio = classFromName(app, "RecRoom", "Radio");
        if (!cRadio) {
            cRadio = classFromName(app, "", "Radio");
        }
        cRadioScreen = classFromName(app, "RecRoom", "RadioScreen");
        if (!cRadioScreen) {
            cRadioScreen = classFromName(app, "", "RadioScreen");
        }
        cSfxTrack = classFromName(app, "RecRoom", "SFXTrack");
        if (!cSfxTrack) {
            cSfxTrack = classFromName(app, "", "SFXTrack");
        }
        if (!probeLogged) {
            probeLogged = true;
            LogClassMethods("Radio", cRadio);
            LogClassMethods("RadioScreen", cRadioScreen);
            LogClassMethods("SFXTrack", cSfxTrack);
        }
        if (!cRadio) {
            if (!nativeFailed) {
                nativeFailed = true;
                Log("[Radio] probe FAILED radio=0 sfx=%d screen=%d; native extension off", !!cSfxTrack,
                    !!cRadioScreen);
            }
            return false;
        }
        fTracks = FieldOffset(cRadio, "tracks");
        fAudioSource = FieldOffset(cRadio, "audioSource");
        fTrackText = FieldOffset(cRadio, "trackTextMesh");
        if (cSfxTrack) {
            fFriendly = FieldOffset(cSfxTrack, "friendlyName");
            fClip = FieldOffset(cSfxTrack, "clip");
            fGuid = FieldOffset(cSfxTrack, "guid");
        }
        mNowPlaying = Method(cRadio, "GetNowPlayingString", 0);
        tRadio = TypeOf(cRadio);
        Log("[Radio] probe fields tracks=%d audioSource=%d trackText=%d sfxClass=%d "
            "friendly=%d clip=%d guid=%d nowPlaying=%d find=%d clone=%d arrayNew=%d",
            fTracks, fAudioSource, fTrackText, !!cSfxTrack, fFriendly, fClip, fGuid, !!mNowPlaying,
            !!mFindObjects, !!mClone, !!byteArrayNew);
        if (fTracks < 0 || fAudioSource < 0 || !tRadio || !mFindObjects || !mClone || !byteArrayNew) {
            nativeFailed = true;
            Log("[Radio] probe FAILED field/method missing; native extension off (log-only)");
            return false;
        }
        nativeResolved = true;
        Log("[Radio] native helpers resolved; scanning Radio props (sfx class %s)",
            cSfxTrack ? "named" : "deferred to instance");
        return true;
    }
    // 2026: the element track class is not named RecRoom.SFXTrack (probe: class=null).
    // Derive it from a live tracks[] element and resolve its fields by name.
    static bool EnsureTrackFields(void* track) {
        if (fFriendly >= 0 && fClip >= 0) {
            return true;
        }
        void* tc = track ? objectClass(track) : nullptr;
        if (!tc) {
            return false;
        }
        if (!cSfxTrack) {
            cSfxTrack = tc;
            fFriendly = FieldOffset(tc, "friendlyName");
            fClip = FieldOffset(tc, "clip");
            fGuid = FieldOffset(tc, "guid");
            Log("[Radio] track class from instance: %s ns=%s friendly=%d clip=%d guid=%d", ClassName(tc),
                ClassNs(tc), fFriendly, fClip, fGuid);
        }
        return fFriendly >= 0 && fClip >= 0;
    }
    static bool ExtendRadio(void* inst, void* arr) {
        // Clone 9 distinct native SFXTracks (distinct cloned GUIDs; room-save
        // persistence by GUID may restore the native twin - known v1 limit),
        // rename to stations, placeholder clip = that track's native clip
        // (ducked to 0 while the station buffers, then replaced by stream).
        // Works for any native list length 1..41 (new accounts have 8 in Orientation).
        const size_t base = ArrayLen(arr);
        if (base == 0 || base > 41) {
            Log("[Radio] extend skipped: base len=%zu (expected 1..41)", base);
            return false;
        }
        const size_t total = base + size_t(kStationCount);
        void* next = byteArrayNew(objectClass(arr), total);
        if (!next || ArrayLen(next) != total) {
            Log("[Radio] native array alloc failed len=%zu", ArrayLen(next));
            return false;
        }
        for (size_t i = 0; i < base; ++i) {
            void** slot = &At<void*>(next, 0x20 + int32_t(i * 8));
            *slot = ArrayAt(arr, i);
            if (writeBarrier) {
                writeBarrier(slot, *slot);
            }
        }
        for (int i = 0; i < kStationCount; ++i) {
            void* src = ArrayAt(arr, size_t(i) % base);
            void* clone = src ? Clone(src) : nullptr;
            if (!clone) {
                Log("[Radio] native SFXTrack clone %d failed; extension aborted", i);
                return false; // old array untouched
            }
            WriteField(clone, fFriendly, Str(kStations[i].name));
            // clip field keeps cloned native clip as placeholder.
            placeholderClip[i] = At<void*>(clone, fClip);
            SetName(clone, kStations[i].name);
            void** slot = &At<void*>(next, 0x20 + int32_t((base + size_t(i)) * 8));
            *slot = clone;
            if (writeBarrier) {
                writeBarrier(slot, clone);
            }
            UiRuntime::Remember(clone);
        }
        UiRuntime::Remember(next);
        UiRuntime::Remember(inst);
        WriteField(inst, fTracks, next);
        ForgetRadioExt(inst);
        radioExt.push_back({ inst, int(base) });
        char first[64], last[64];
        TrackNameAscii(ArrayAt(next, base), first, sizeof(first));
        TrackNameAscii(ArrayAt(next, total - 1), last, sizeof(last));
        Log("[Radio] native EXTENDED tracks %zu->%zu firstStation='%s' lastStation='%s' inst=%p", base, total, first, last, inst);
        return true;
    }
    static int ParseNowPlaying(void* inst, char* buf, int cap) {
        buf[0] = 0;
        void* str = nullptr;
        if (mNowPlaying) {
            bool ok = false;
            str = Call(mNowPlaying, inst, {}, &ok);
            if (!ok) {
                str = nullptr;
            }
        }
        if (!str && fTrackText >= 0 && fText >= 0) {
            void* label = At<void*>(inst, fTrackText);
            if (label && Alive(label)) {
                str = At<void*>(label, fText);
            }
        }
        if (!str) {
            return 0;
        }
        NameAscii(str, buf, cap);
        int n = 0;
        const char* p = buf;
        while (*p >= '0' && *p <= '9') {
            n = n * 10 + (*p++ - '0');
        }
        return (*p == '/' && n >= 1 && n <= 99) ? n : 0;
    }
    static void NativeScanUnsafe(ULONGLONG now) {
        if (!enabled) {
            return;
        }
        const bool busy = (currentPick > 0 || pendingNativeTrack > 0 || radioPendingPick >= 0);
        // v1.1.71: low-end optimization - fewer main-thread IL2CPP polls per
        // second (the 450 ms settle already dominates station detection).
        ULONGLONG scanEvery = busy ? 150 : (bgTick ? 4000 : 400); // v88 instant detect
        if (now - lastNativeScan < scanEvery) {
            return;
        }
        lastNativeScan = now;
        if (!ResolveNative()) {
            return;
        }
        auto inspect = [&](void* inst, size_t i) {
            if (!inst || !Alive(inst)) {
                return;
            }
            void* tracks = At<void*>(inst, fTracks);
            size_t len = ArrayLen(tracks);
            if (!IsRadioExtended(inst)) {
                ForgetRadioExt(inst); // stale map entry / different prop at this address
                const size_t base = len;
                if (base < 1 || base > 41) {
                    static size_t lastLen = 0;
                    if (len != lastLen) {
                        lastLen = len;
                        Log("[Radio] probe instance %zu tracks len=%zu; untouched", i, len);
                    }
                    return;
                }
                void* track0 = ArrayAt(tracks, 0);
                if (!EnsureTrackFields(track0)) {
                    Log("[Radio] probe instance %zu tracks=%zu trackFields=missing (class=%s friendly=%d clip=%d)",
                        i, len, track0 ? ClassName(objectClass(track0)) : "null", fFriendly, fClip);
                    return;
                }
                char n0[64], nLast[64];
                TrackNameAscii(ArrayAt(tracks, 0), n0, sizeof(n0));
                TrackNameAscii(ArrayAt(tracks, base - 1), nLast, sizeof(nLast));
                Log("[Radio] probe instance %zu tracks=%zu first='%s' last='%s' guidOff=%d", i, len, n0, nLast, fGuid);
                if (!ExtendRadio(inst, tracks)) {
                    Log("[Radio] probe extension failed for instance %zu", i);
                }
                return;
            }
            char buf[96];
            int track = ParseNowPlaying(inst, buf, sizeof(buf));
            const int stationPick = StationPickForTrack(track, inst);
            if (stationPick > 0) {
                // Another radio prop is already playing a station: do not steal
                // playback from it every scan.
                if (activeRadio && activeRadio != inst && Alive(activeRadio)) {
                    char abuf[96];
                    int atrack = ParseNowPlaying(activeRadio, abuf, sizeof(abuf));
                    if (StationPickForTrack(atrack, activeRadio) > 0) {
                        return;
                    }
                }
                void* src = At<void*>(inst, fAudioSource);
                if (!src || !Alive(src)) {
                    return;
                }
                // v1.1.57: adopt the source and mute the native placeholder
                // immediately, even while the track is still settling, so fast
                // Next/Prev runs never leak a native Rec Room OST clip.
                if (inst != activeRadio || src != source) {
                    activeRadio = inst;
                    source = src;
                }
                // Capture the prop's own volume BEFORE the first mute below;
                // StartStation can then use it as the stream base level.
                if (nativeVol < 0.f && mSrcGetVolume && Alive(src)) {
                    float captured = Unbox<float>(Call(mSrcGetVolume, src, {}), -1.f);
                    if (captured > 0.001f && captured <= 1.f) {
                        nativeVol = captured;
                    }
                }
                if (state != Playing) {
                    MuteSourceNow(); // v88: never mute a playing station to switch
                }
                if (track != pendingNativeTrack || inst != pendingNativeInst) {
                    pendingNativeTrack = track;
                    pendingNativeInst = inst;
                    pendingNativeSince = now;
                    pickStartTick = now;
                    Log("[Radio] native track candidate %d '%s'; waiting settle", track, buf);
                    StartSpeculative(stationPick); // v88: load part 1 during settle
                } else if (track != appliedNativeTrack && now - pendingNativeSince >= 200) {
                    nativeStationSeen = track;
                    if (radioPendingPick != stationPick || radioPendingTrack != track) {
                        radioPendingPick = stationPick; // 1..9, Pump starts it
                        radioPendingTrack = track;
                        Log("[Radio] native station settled track=%d pick=%d '%s' inst=%p src=%p",
                            track, stationPick, buf, inst, src);
                    }
                }
            } else if (inst == activeRadio && track > 0) {
                DisposeSpec(); // back on a native track: no speculative load
                // Only a parsed native track turns the station off; an unreadable
                // now-playing string (track 0) must not stop working playback.
                pendingNativeTrack = 0;
                pendingNativeSince = 0;
                pendingNativeInst = nullptr;
                if (currentPick > 0 || nativeStationSeen > 0) {
                    Log("[Radio] native back to track=%d '%s'; station off", track, buf);
                    nativeStationSeen = 0;
                    appliedNativeTrack = 0;
                    radioPendingPick = 0;
                    radioPendingTrack = 0;
                }
            }
        };
        bool activeAlive = activeRadio && Alive(activeRadio);
        if (activeAlive) {
            inspect(activeRadio, 0);
        }
        // v1.1.68: slower full scene scan that extends EVERY Radio prop in the
        // room (other props, Maker-Pen-spawned radios, a room after a scene
        // change) - v1.1.67 returned after the first adopted prop, so other
        // radios kept the native list with no stations.
        // v1.1.70: full-scene FindObjects was running every ~0.5-1 s (even in
        // rooms with no radio), hitching loading and room transitions.
        // v1.1.71: FindObjectsOfType over the whole room is the expensive
        // part of the scan. Once a Radio prop is adopted it only runs as a
        // sparse sweep (and immediately after a scene change, because
        // radioSceneReset clears lastFullSceneScan). With no adopted prop yet
        // it still runs often enough to pick the radio up quickly.
        ULONGLONG sceneEvery = activeAlive ? (busy ? 15000 : (bgTick ? 15000 : 5000))
                                           : (busy ? 1500 : (bgTick ? 8000 : 2500));
        if (now - lastFullSceneScan >= sceneEvery) {
            lastFullSceneScan = now;
            bool inactive = true;
            void* arr = Call(mFindObjects, nullptr, {tRadio, &inactive});
            size_t count = (std::min)(ArrayLen(arr), size_t(16));
            static size_t lastCount = size_t(-1);
            if (count != lastCount) {
                lastCount = count;
                Log("[Radio] native scan instances=%zu", count);
            }
            for (size_t i = 0; i < count; ++i) {
                void* inst = ArrayAt(arr, i);
                if (!inst || !Alive(inst)) {
                    continue;
                }
                if (activeAlive && inst == activeRadio) {
                    continue; // already inspected above
                }
                inspect(inst, i);
            }
            // Drop extension records for destroyed props (roots keep live ones valid).
            for (size_t i = 0; i < radioExt.size();) {
                if (!radioExt[i].inst || !Alive(radioExt[i].inst)) {
                    radioExt[i] = radioExt.back();
                    radioExt.pop_back();
                } else {
                    ++i;
                }
            }
        }
    }
    static void NativeScan(ULONGLONG now) {
        __try {
            NativeScanUnsafe(now);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            Log("[Radio] native scan fault; extension/detection paused this tick");
            lastNativeScan = now + 5000; // back off, do not fault-loop
        }
    }

    // ---- pump ----------------------------------------------------------------------
    static void PumpUnsafe() {
        if (!enabled) {
            return;
        }
        ULONGLONG now = GetTickCount64();
        // 40 ms service while a station plays so a prefetched 60 s part can be
        // handed to PlayOneShot at the boundary with no audible gap.
        // v1.1.71: low-end optimization - the 40 ms tick is only needed when
        // the next part is ready to swap in at the boundary. Everything else
        // (volume/clip reassert, prefetch progress, pause/silence watchdogs)
        // runs at 120 ms while playing, cutting steady playback churn ~3x.
        ULONGLONG interval =
            state == Playing ? (prefetchReady ? 40 : 120)
                             : ((currentPick > 0 || pendingNativeTrack > 0 || radioPendingPick >= 0)
                                    ? 150
                                    : (bgTick ? 1000 : 150)); // v88 instant detect
        if (now - lastPumpTick < interval) {
            return;
        }
        lastPumpTick = now;
        NativeScan(now); // probe/extend/detect; may set radioPendingPick
        if (pendingNativeTrack > 0 && IsStationTrack(pendingNativeTrack, pendingNativeInst) &&
            state != Playing) {
            MuteSourceNow(); // v88: current station keeps playing until swap
        }

        if (radioPendingPick >= 0) {
            int pick = radioPendingPick;
            int pendingTrack = radioPendingTrack;
            radioPendingPick = -1;
            radioPendingTrack = 0;
            if (pick > 0) {
                // v1.1.68: remember the RAW now-playing track number for this
                // prop (base+1..base+9). The old code stored s.id (42..50), which
                // never matched the displayed number on a shorter 8-track/new-
                // account radio list and restarted the station every 450 ms.
                appliedNativeTrack = pendingTrack > 0
                                         ? pendingTrack
                                         : (activeRadio && Alive(activeRadio)
                                                ? BaseForRadio(activeRadio) + pick
                                                : 0);
            }
            StartStation(pick);
            return; // one transition per pump tick
        }
        if (state == Idle && currentPick >= 1 && currentPick <= kStationCount && retryAtTick &&
            now >= retryAtTick && !resolveFailed) {
            int pick = currentPick;
            retryAtTick = 0;
            Log("[Radio] retry station %d (muted)", pick);
            StartStation(pick);
            return;
        }
        if (state == Idle || currentPick < 1 || currentPick > kStationCount) {
            return;
        }
        const Station& s = kStations[currentPick - 1];
        KeepBackgroundAudio();
        if (!source || !Alive(source) || !activeRadio || !Alive(activeRadio)) {
            // v1.1.69: the prop can be destroyed/reloaded during room loads. Drop
            // stale pointers and keep the pick: NativeScan re-adopts a returning
            // radio prop showing the station (or the retry path restarts it).
            if (state == Playing || state == Buffering) {
                Log("[Radio] native radio/source died; waiting for a radio prop");
            }
            StopCurrent(false);
            source = nullptr;
            activeRadio = nullptr;
            pendingNativeInst = nullptr;
            nativeStationSeen = 0;
            retryAtTick = now + 2000;
            return;
        }

        if (state == Buffering) {
            if (!keepPlayingWhileBuffering) {
                MuteSourceNow();
            }
            if (mSrcIsPlaying && !keepPlayingWhileBuffering) {
                bool audible = Unbox<bool>(Call(mSrcIsPlaying, source, {}), false);
                if (audible) {
                    if (mSrcStop) {
                        Call(mSrcStop, source, {});
                    }
                    MuteSourceNow();
                    Log("[Radio] stopped native placeholder while buffering");
                }
            }
            if (!request) {
                Log("[Radio] request lost while buffering; retrying");
                if (keepPlayingWhileBuffering) {
                    keepPlayingWhileBuffering = false;
                    state = Idle; // old clip keeps playing until retry
                } else {
                    StopCurrent(false);
                }
                retryAtTick = now + 2000;
                return;
            }
            bool done = Unbox<bool>(Call(mReqIsDone, request, {}), false);
            int32_t result = Unbox<int32_t>(Call(mReqResult, request, {}), 0);
            uint64_t got = mReqDownloaded ? Unbox<uint64_t>(Call(mReqDownloaded, request, {}), 0) : 0;
            if (got > requestLastBytes) {
                requestLastBytes = got;
                requestProgressTick = now;
            }
            if (done && result != 1) {
                char err[128] = "";
                if (mReqError) {
                    NameAscii(Call(mReqError, request, {}), err, sizeof(err));
                }
                Log("[Radio] part 1 stream failed result=%d downloaded=%llu err='%s'; retrying muted",
                    result, (unsigned long long)got, err);
                if (IsLocalStation(s)) {
                    // Local part failed to decode: stream this station next try.
                    radioLocalReady[s.id - 41] = false;
                    Log("[Radio] local part failed id=%d; switching to stream fallback", s.id);
                }
                if (keepPlayingWhileBuffering) {
                    if (request && mReqDispose) {
                        Call(mReqDispose, request, {});
                    }
                    request = nullptr;
                    keepPlayingWhileBuffering = false;
                    state = Idle; // old clip keeps playing until retry
                } else {
                    StopCurrent(false);
                }
                retryAtTick = now + 2000;
                return;
            }
            if (done) {
                Log("[Radio] part 1 buffered %llu bytes; starting at 0.0", (unsigned long long)got);
                BeginInitialPlayback(s, now);
                return;
            }
            // v1.1.70: only time out a buffer download when bytes stop arriving
            // (25 s without progress), not because a slow link takes >40 s.
            if (now - requestProgressTick > 25000 || now - bufferStartTick > 240000) {
                Log("[Radio] part %d buffer stalled %llums got=%llu; retrying", requestPart + 1,
                    (unsigned long long)(now - bufferStartTick), (unsigned long long)got);
                if (keepPlayingWhileBuffering) {
                    if (request && mReqDispose) {
                        Call(mReqDispose, request, {});
                    }
                    request = nullptr;
                    keepPlayingWhileBuffering = false;
                    state = Idle; // old clip keeps playing until retry
                } else {
                    StopCurrent(false);
                }
                retryAtTick = now + 2000;
            }
            return;
        }

        // Playing: manage one prefetched next part and a dsp-time boundary.
        // v1.1.57 guard: if the native radio took the AudioSource back
        // (placeholder clip or volume reset), reassert our stream immediately.
        float expectVol = 0.f;
        if (source && Alive(source)) {
            float base = nativeVol >= 0.f ? nativeVol : userVol;
            expectVol = (std::max)(
                0.f, (std::min)(1.f, base * powf(10.f, s.gainDb / 20.f) * kVolumeBump));
            if (mSrcGetVolume) {
                float have = Unbox<float>(Call(mSrcGetVolume, source, {}), expectVol);
                if (fabsf(have - expectVol) > 0.02f) {
                    Call(mSrcSetVolume, source, {&expectVol});
                }
            }
            // v1.1.69: the native Radio component can take the AudioSource back
            // (restore its placeholder clip, or re-enable itself) and leave the
            // source silent/native forever. Verify every second that the clip is
            // still our stream part; if not, put it back and resume.
            if (mSrcGetClip && ownedSourceClip && now - lastClipCheckTick >= 1000) {
                lastClipCheckTick = now;
                void* curClip = Call(mSrcGetClip, source, {});
                if (curClip != ownedSourceClip) {
                    Log("[Radio] source clip was replaced by native radio; restoring stream part %d",
                        partIndex + 1);
                    Call(mSrcSetClip, source, {ownedSourceClip});
                    if (mSrcSetLoop) {
                        bool noLoop = false;
                        Call(mSrcSetLoop, source, {&noLoop});
                    }
                    Call(mSrcSetVolume, source, {&expectVol});
                    if (mSrcPlay) {
                        Call(mSrcPlay, source, {});
                    }
                    paused = false;
                    pausedAtTick = 0;
                    playingSinceTick = now;
                    lastSoundTick = now;
                }
            }
        }
        double dspNow = DspNow();
        if (retireReq && dspNow >= retireAtDsp) {
            if (mReqDispose) {
                Call(mReqDispose, retireReq, {});
            }
            retireReq = nullptr;
        }
        if (prefetchReq) {
            bool done = Unbox<bool>(Call(mReqIsDone, prefetchReq, {}), false);
            int32_t result = Unbox<int32_t>(Call(mReqResult, prefetchReq, {}), 0);
            if (!done) {
                uint64_t pgot =
                    mReqDownloaded ? Unbox<uint64_t>(Call(mReqDownloaded, prefetchReq, {}), 0) : 0;
                if (pgot > prefetchLastBytes) {
                    prefetchLastBytes = pgot;
                    prefetchProgressTick = now;
                }
            }
            // v1.1.70: keep a slow-but-moving download alive; only a stalled
            // connection (25 s with no new bytes) or a 4-minute ceiling retries.
            if (!done && prefetchStartTick &&
                (now - prefetchProgressTick > 25000 || now - prefetchStartTick > 240000)) {
                Log("[Radio] prefetch part %d stalled %llums bytes=%llu; retrying", prefetchPart + 1,
                    (unsigned long long)(now - prefetchStartTick),
                    (unsigned long long)prefetchLastBytes);
                if (mReqDispose) {
                    Call(mReqDispose, prefetchReq, {});
                }
                prefetchReq = nullptr;
                prefetchPart = -1;
                prefetchStartTick = 0;
                nextPrefetchAtTick = now + 1500;
            } else if (done) {
                if (result != 1) {
                    char err[128] = "";
                    if (mReqError) {
                        NameAscii(Call(mReqError, prefetchReq, {}), err, sizeof(err));
                    }
                    Log("[Radio] part %d prefetch failed result=%d err='%s'; will retry",
                        prefetchPart + 1, result, err);
                    if (mReqDispose) {
                        Call(mReqDispose, prefetchReq, {});
                    }
                    prefetchReq = nullptr;
                    prefetchPart = -1;
                    nextPrefetchAtTick = now + 1500;
                } else {
                    void* handler = Call(mReqGetHandler, prefetchReq, {});
                    void* c = handler ? Call(mHandlerGetClip, handler, {}) : nullptr;
                    if (!c) {
                        Log("[Radio] part %d prefetched clip null; will retry", prefetchPart + 1);
                        if (mReqDispose) {
                            Call(mReqDispose, prefetchReq, {});
                        }
                        prefetchReq = nullptr;
                        prefetchPart = -1;
                        nextPrefetchAtTick = now + 1500;
                    } else {
                        float len = mClipLength ? Unbox<float>(Call(mClipLength, c, {}), 0.f) : 0.f;
                        prefetchClip = c;
                        prefetchClipLen = double(len > 0.f ? len : 60.0);
                        prefetchReady = true;
                        Log("[Radio] prefetched part %d/%d len=%.1f", prefetchPart + 1, StationPartCount(s),
                            prefetchClipLen);
                    }
                }
            }
        }
        double effectiveNow = dspNow;
        double remaining = (partStartDsp + curClipLen) - dspNow;
        bool playing = mSrcIsPlaying ? Unbox<bool>(Call(mSrcIsPlaying, source, {}), true) : true;
        if (playing) {
            lastSoundTick = now;
        }
        if (paused) {
            if (playing && now - playingSinceTick > 300) {
                partStartDsp += dspNow - pauseAtDsp;
                paused = false;
                pausedAtTick = 0;
                playingSinceTick = now;
                lastSoundTick = now;
                Log("[Radio] playback resumed");
            } else if (pausedAtTick && now - pausedAtTick > 4000) {
                // v1.1.57 watchdog: never stay stuck silent after a pause/hiccup.
                partStartDsp += dspNow - pauseAtDsp;
                paused = false;
                pausedAtTick = 0;
                playingSinceTick = now;
                if (source && Alive(source) && mSrcPlay) {
                    Call(mSrcPlay, source, {});
                }
                Log("[Radio] pause watchdog resumed playback");
            } else {
                effectiveNow = pauseAtDsp;
                remaining = (partStartDsp + curClipLen) - effectiveNow;
            }
        } else if (!playing && now - playingSinceTick > 800 && remaining > 0.75) {
            paused = true;
            pauseAtDsp = dspNow;
            pausedAtTick = now;
            Log("[Radio] native pause detected (%.1fs left in part)", remaining);
        }

        // v1.1.70: if the next part is already downloading and still making
        // progress, wait for it instead of throwing the download away.
        const int partCount = StationPartCount(s);
        int nextPart = partIndex + 1;
        if (nextPart >= partCount) {
            nextPart = 0;
        }
        bool nextInFlight = prefetchReq && prefetchPart == nextPart && prefetchStartTick &&
                            now - prefetchProgressTick <= 25000;
        // v1.1.69 hard self-heal: if the source stays silent (no pause state),
        // or a pause survives two watchdogs, restart from the next part instead
        // of leaving the radio dead until the game restarts.
        if (!paused && !playing && !prefetchReady && !nextInFlight && now - lastSoundTick > 6000) {
            Log("[Radio] silent %.1fs; restarting stream at part %d",
                double(now - lastSoundTick) / 1000.0, nextPart + 1);
            if (BeginPartRequest(s, nextPart)) {
                return;
            }
        } else if (paused && !prefetchReady && !nextInFlight && pausedAtTick &&
                   now - pausedAtTick > 9000) {
            Log("[Radio] pause stuck >9s; restarting stream at part %d", nextPart + 1);
            if (BeginPartRequest(s, nextPart)) {
                return;
            }
        }

        // v1.1.69 underrun recovery: the clip ended before the next part was
        // ready (slow network/laptop). Request the next part fresh immediately
        // unless a healthy download for that part is already in flight (v1.1.70).
        if (!prefetchReady && !nextInFlight && remaining < -0.75) {
            Log("[Radio] part %d underrun %.2fs; requesting part %d", partIndex + 1, -remaining,
                nextPart + 1);
            if (BeginPartRequest(s, nextPart)) {
                return;
            }
        }

        // Start prefetching the next 15 s part while the current one plays
        // (local cache part or network Range; v88 local parts prefetch too).
        if (!prefetchReq && !prefetchReady && now >= nextPrefetchAtTick) {
            int next = partIndex + 1;
            if (next >= partCount) {
                next = 0; // full mix loops from the top once the last part ends
            }
            QueuePrefetch(s, next);
        }
        // v1.1.70: swap a ready next part even while the source is paused or
        // stopped, so playback resumes the moment the prefetch lands.
        if (prefetchReady && remaining <= 0.045) {
            double oldLen = curClipLen;
            double oldStart = partStartDsp;
            int newPart = prefetchPart;
            // v1.1.62: always swap the AudioSource's own clip at the boundary so
            // source.clip/isPlaying stay truthful for the pause watchdog and the
            // next prefetch (PlayOneShot left the old 60 s clip attached).
            if (source && Alive(source) && mSrcSetClip) {
                Call(mSrcSetClip, source, {prefetchClip});
                ownedSourceClip = prefetchClip;
                if (mSrcPlay) {
                    Call(mSrcPlay, source, {});
                }
            }
            if (retireReq && mReqDispose) {
                Call(mReqDispose, retireReq, {});
            }
            retireReq = request;
            retireAtDsp = DspNow() + 2.0;
            request = prefetchReq;
            prefetchReq = nullptr;
            clip = prefetchClip;
            prefetchClip = nullptr;
            prefetchReady = false;
            prefetchPart = -1;
            curClipLen = prefetchClipLen > 0.0 ? prefetchClipLen : 60.0;
            if (remaining < -0.25) {
                partStartDsp = DspNow();
                Log("[Radio] part boundary gap %.2fs; resynced to now", -remaining);
            } else {
                partStartDsp = oldStart + oldLen;
            }
            partIndex = newPart;
            paused = false;
            pausedAtTick = 0;
            playingSinceTick = now;
            lastSoundTick = now;
            nextPrefetchAtTick = 0;
            TitleForState();
            Log("[Radio] part %d/%d %s started (len=%.1f)", partIndex + 1, partCount, s.name,
                curClipLen);
        }
    }

    static void OnPumpFault() {
        // Drop raw pointers so a stale object cannot fault every tick;
        // next Settings open rebuilds/adopts the card, next pick re-resolves
        // the host. Audio resolution stays latched as-is.
        SetNativeRadioEnabled(true);
        pendingNativeTrack = 0;
        pendingNativeSince = 0;
        appliedNativeTrack = 0;
        ownedSourceClip = nullptr;
        specReq = nullptr;
        specPick = 0;
        keepPlayingWhileBuffering = false;
        request = nullptr;
        prefetchReq = nullptr;
        retireReq = nullptr;
        clip = nullptr;
        prefetchClip = nullptr;
        prefetchReady = false;
        prefetchPart = -1;
        requestPart = -1;
        partIndex = 0;
        paused = false;
        nativeLoopSaved = false;
        host = nullptr;
        source = nullptr;
        card = nullptr;
        options.clear();
        optionLabels.clear();
        titleLabel = nullptr;
        lastTitle[0] = 0;
        state = Idle;
        currentPick = 0;
        radioExt.clear();
        activeRadio = nullptr;
        nativeStationSeen = 0;
        nativeVol = -1.f;
        retryAtTick = 0;
        nextPrefetchAtTick = 0;
        Log("[Radio] pump fault; radio off, cached pointers dropped");
    }
    static void Pump() {
        if (inPump) return;
        inPump = true;
        __try {
            EnsureBackgroundPump();
            PumpUnsafe();
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            OnPumpFault();
        }
        inPump = false;
    }

    // ---- card helpers (lazy, enabled-only) -------------------------------------------
    // Themes::Start (which used to resolve the card-clone helpers) stays
    // OFF on current main; Ultra::ResolveShared/TextFix::ResolveUi fill
    // only a subset. Fill exactly the missing globals CloneOptionCard and
    // friends need, mirroring Themes::Start's resolution, on first card
    // build (Settings open, main thread) -- never on the loading path and
    // never when radio is disabled. All-or-nothing with a session latch.
    static bool ResolveCardHelpers() {
        if (cardHelpersResolved) {
            return true;
        }
        if (cardHelpersFailed) {
            return false;
        }
        void* core = Image("UnityEngine.CoreModule");
        void* ui = Image("UnityEngine.UI");
        void* tmp = Image("Unity.TextMeshPro");
        if (!core || !ui || !tmp) {
            Log("[Radio] card helper images missing core=%d ui=%d tmp=%d", !!core, !!ui, !!tmp);
            cardHelpersFailed = true;
            return false;
        }
        if (!cObject) {
            cObject = classFromName(core, "UnityEngine", "Object");
        }
        if (!cComponent) {
            cComponent = classFromName(core, "UnityEngine", "Component");
        }
        if (!cGameObject) {
            cGameObject = classFromName(core, "UnityEngine", "GameObject");
        }
        if (!cTransform) {
            cTransform = classFromName(core, "UnityEngine", "Transform");
        }
        if (!cRectTransform) {
            cRectTransform = classFromName(core, "UnityEngine", "RectTransform");
        }
        if (!cGraphic) {
            cGraphic = classFromName(ui, "UnityEngine.UI", "Graphic");
        }
        if (!cButton) {
            cButton = classFromName(ui, "UnityEngine.UI", "Button");
        }
        if (!cSelectable) {
            cSelectable = classFromName(ui, "UnityEngine.UI", "Selectable");
        }
        if (!cTmpText) {
            cTmpText = classFromName(tmp, "TMPro", "TMP_Text");
        }
        if (fCachedPtr < 0) {
            fCachedPtr = FieldOffset(cObject, "m_CachedPtr");
        }
        if (fColor < 0) {
            fColor = FieldOffset(cGraphic, "m_Color");
        }
        if (fText < 0) {
            fText = FieldOffset(cTmpText, "m_text");
        }
        if (!mGetGameObject) {
            mGetGameObject = Method(cComponent, "get_gameObject", 0);
        }
        if (!mGetTransform) {
            mGetTransform = Method(cComponent, "get_transform", 0);
        }
        if (!mGetParent) {
            mGetParent = Method(cTransform, "get_parent", 0);
        }
        if (!mSetParent) {
            mSetParent = Method(cTransform, "SetParent", 2);
        }
        if (!mGetSibling) {
            mGetSibling = Method(cTransform, "GetSiblingIndex", 0);
        }
        if (!mSetSibling) {
            mSetSibling = Method(cTransform, "SetSiblingIndex", 1);
        }
        if (!mChildCount) {
            mChildCount = Method(cTransform, "get_childCount", 0);
        }
        if (!mGetChild) {
            mGetChild = Method(cTransform, "GetChild", 1);
        }
        if (!mGoTransform) {
            mGoTransform = Method(cGameObject, "get_transform", 0);
        }
        if (!mSetActive) {
            mSetActive = Method(cGameObject, "SetActive", 1);
        }
        if (!mSetName) {
            mSetName = Method(cObject, "set_name", 1);
        }
        if (!mGetName) {
            mGetName = Method(cObject, "get_name", 0);
        }
        if (!mClone) {
            mClone = Method(cObject, "Internal_CloneSingle", 1);
        }
        // Themes::Start (which used to resolve this) is OFF on current
        // main; without it ResolveNative's gate always failed and the
        // native radio stayed 41/41 (v1.1.51 owner test).
        if (!mFindObjects) {
            mFindObjects = Method(cObject, "FindObjectsOfType", 2);
        }
        if (!mDestroy) {
            mDestroy = Method(cObject, "Destroy", 1);
        }
        if (!mDestroyImmediate) {
            mDestroyImmediate = Method(cObject, "DestroyImmediate", 1);
        }
        if (!mGetComponents) {
            mGetComponents = Method(cGameObject, "GetComponentsInternal", 6);
        }
        if (!mAddComponent) {
            mAddComponent = Method(cGameObject, "AddComponent", 1);
        }
        if (!mTmpSetText) {
            mTmpSetText = Method(cTmpText, "set_text", 1);
        }
        if (!mSetColor) {
            mSetColor = Method(cGraphic, "set_color", 1);
        }
        if (!mSetTransition) {
            mSetTransition = Method(cSelectable, "set_transition", 1);
        }
        if (!mGetRect) {
            mGetRect = Method(cRectTransform, "get_rect", 0);
        }
        if (!tGraphic) {
            tGraphic = TypeOf(cGraphic);
        }
        if (!tComponent) {
            tComponent = TypeOf(cComponent);
        }
        if (!tTmpText) {
            tTmpText = TypeOf(cTmpText);
        }
        if (!tButton) {
            tButton = TypeOf(cButton);
        }
        bool ok = cObject && cComponent && cGameObject && cTransform && cGraphic && cButton && cTmpText &&
                  fCachedPtr >= 0 && fText >= 0 && mGetGameObject && mGetTransform && mGetParent &&
                  mSetParent && mGetSibling && mSetSibling && mChildCount && mGetChild && mGoTransform &&
                  mSetActive && mSetName && mGetName && mClone && mDestroy && mDestroyImmediate &&
                  mFindObjects && mGetComponents && mAddComponent && mTmpSetText && mSetTransition &&
                  tGraphic && tComponent && tTmpText && tButton;
        if (!ok) {
            Log("[Radio] card helper resolution incomplete; no radio card this session");
            cardHelpersFailed = true;
            return false;
        }
        cardHelpersResolved = true;
        Log("[Radio] card helpers resolved");
        return true;
    }
    // Called from Ultra::Clear (scene unload / UiRuntime fault) before
    // UiRuntime releases GCHandle roots: drop card pointers only.
    // Playback/host/request are untouched (host is DontDestroyOnLoad);
    // the next Settings open rebuilds/adopts the card.
    // v1.1.68: called from the UiRuntime scene-unload hook. The Radio prop and
    // its AudioSource belong to the unloaded scene, so stop cleanly and drop
    // every cached pointer; the next room's radio props are extended fresh.
    static void ResetSceneState() {
        __try {
            StopCurrentUnsafe(true);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
        activeRadio = nullptr;
        source = nullptr;
        host = nullptr;
        card = nullptr;
        options.clear();
        optionLabels.clear();
        titleLabel = nullptr;
        lastTitle[0] = 0;
        radioExt.clear();
        pendingNativeTrack = 0;
        pendingNativeSince = 0;
        pendingNativeInst = nullptr;
        appliedNativeTrack = 0;
        radioPendingPick = -1;
        radioPendingTrack = 0;
        nativeStationSeen = 0;
        nativeVol = -1.f;
        nativeLoopSaved = false;
        currentPick = 0;
        lastNativeScan = 0;
        lastFullSceneScan = 0;
    }
    static void ClearCard() {
        card = nullptr;
        options.clear();
        optionLabels.clear();
        titleLabel = nullptr;
        lastTitle[0] = 0;
    }

    // ---- card ------------------------------------------------------------------------
    // Bounded recursive scan for FluxOptR<i> under an adopted card.
    static void ScanOptions(void* go, int depth, int& budget) {
        if (!go || depth > 8 || budget-- <= 0) {
            return;
        }
        char name[32] = "";
        NameAscii(Call(mGetName, go, {}), name, sizeof(name));
        if (!strncmp(name, "FluxOptR", 8) && name[8] >= '0' && name[8] <= '9' && !name[9]) {
            int idx = name[8] - '0';
            if (idx <= kStationCount && !options[size_t(idx)]) {
                options[size_t(idx)] = go;
            }
        }
        void* t = Call(mGoTransform, go, {});
        int32_t count = t ? Unbox<int32_t>(Call(mChildCount, t, {}), 0) : 0;
        for (int32_t i = 0; i < count && i < 64; ++i) {
            void* child = Call(mGetChild, t, {&i});
            ScanOptions(child ? GameObjectOf(child) : nullptr, depth + 1, budget);
        }
    }
    // Title label may already read "Flux Radio - 42 FLUX FM" on adopt, so
    // match by prefix, not exact text. Bounded label scan.
    static void* FindTitleLabel() {
        void* arr = card ? ComponentsIn(card, tTmpText) : nullptr;
        size_t n = (std::min)(ArrayLen(arr), size_t(128));
        for (size_t i = 0; i < n; ++i) {
            void* label = ArrayAt(arr, i);
            if (label && StrStarts(TmpText(label), L"Flux Radio")) {
                return label;
            }
        }
        return nullptr;
    }
    static void BuildCardUnsafe(void* gqLabel) {
        if (!enabled || !gqLabel || !ResolveCardHelpers()) {
            return;
        }
        if (card && Alive(card) && options.size() == size_t(kStationCount + 1) && options[0] &&
            options[size_t(kStationCount)]) {
            if (!titleLabel || !Alive(titleLabel)) {
                titleLabel = FindTitleLabel();
                lastTitle[0] = 0;
            }
            RefreshSelection(); // same page reopened; fast path like Ultra
            TitleForState();
            return;
        }
        void* srcCard = SourceCard(gqLabel);
        if (!srcCard) {
            Log("[Radio] Graphics Quality card not found; no radio card");
            return;
        }
        void* container = TransformParent(srcCard);
        if (!container) {
            return;
        }
        // Adopt an existing FluxRadioCard (page rebuilt, our pointer lost)
        // instead of stacking a second card. Bounded sibling scan.
        int32_t siblings = Unbox<int32_t>(Call(mChildCount, container, {}), 0);
        for (int32_t i = 0; i < siblings && i < 64; ++i) {
            void* child = Call(mGetChild, container, {&i});
            void* childGo = child ? GameObjectOf(child) : nullptr;
            if (childGo && StrEq(Call(mGetName, childGo, {}), L"FluxRadioCard")) {
                card = childGo;
                options.assign(size_t(kStationCount + 1), nullptr);
                int budget = 512;
                ScanOptions(card, 0, budget);
                titleLabel = FindTitleLabel();
                lastTitle[0] = 0;
                Log("[Radio] adopted existing Flux Radio card");
                UiRuntime::Remember(card);
                for (void* opt : options) {
                    if (opt) {
                        UiRuntime::Remember(opt);
                    }
                }
                if (titleLabel) {
                    UiRuntime::Remember(titleLabel);
                }
                RefreshSelection();
                TitleForState();
                return;
            }
        }
        int32_t index = Unbox<int32_t>(Call(mGetSibling, srcCard, {}), 0) + 1;
        // 10 options, 2 per row = 5 rows. Layout risk is screenshot-proof
        // territory (design section 3): if the grid breaks the page, the
        // fallback is a single cycling option, not blind layout iteration.
        card = CloneOptionCard(srcCard, container, index, "FluxRadioCard", "Flux Radio", kOptionNames,
                               kStationCount + 1, 2, 'R', options, optionLabels, &titleLabel);
        lastTitle[0] = 0;
        if (!card || options.size() != size_t(kStationCount + 1)) {
            Log("[Radio] card build incomplete (card=%d options=%zu/10)", !!card, options.size());
        } else {
            Log("[Radio] Flux Radio card built under Graphics Quality (Off + 9 stations)");
            UiRuntime::Remember(card);
            for (void* opt : options) {
                if (opt) {
                    UiRuntime::Remember(opt);
                }
            }
            if (titleLabel) {
                UiRuntime::Remember(titleLabel);
            }
        }
        RefreshSelection();
        TitleForState();
    }
    static void BuildCard(void* gqLabel) {
        __try {
            BuildCardUnsafe(gqLabel);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            card = nullptr;
            options.clear();
            optionLabels.clear();
            titleLabel = nullptr;
            Log("[Radio] card build faulted; cached card dropped");
        }
    }

    // ---- enable switch ------------------------------------------------------------------
    static std::wstring RadioFile() {
        wchar_t base[MAX_PATH]{};
        DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", base, MAX_PATH);
        std::wstring dir = (n && n < MAX_PATH) ? std::wstring(base) + L"\\FluxRec" : L".";
        return dir + L"\\radio.txt"; // no CreateDirectory: read-only check
    }
    static bool EnvIsOne(const char* name) {
        char buf[8]{};
        return GetEnvironmentVariableA(name, buf, sizeof(buf)) && buf[0] == '1' && !buf[1];
    }
    // radio.txt: first token "1" enables; optional "vol=0.0-1.0" anywhere in
    // the first 256 bytes tunes volume for duo. Anything else = disabled.
    static bool ReadRadioFile() {
        FILE* f = _wfsopen(RadioFile().c_str(), L"r", _SH_DENYNO);
        if (!f) {
            return false;
        }
        char buf[256]{};
        size_t n = fread(buf, 1, sizeof(buf) - 1, f);
        fclose(f);
        buf[n] = 0;
        const char* vol = strstr(buf, "vol=");
        if (vol) {
            // Bounded manual parse (no <cstdlib> dependency): d[.ddd]
            const char* q = vol + 4;
            float v = 0.f, scale = 0.1f;
            bool any = false;
            while (*q >= '0' && *q <= '9') {
                v = v * 10.f + float(*q++ - '0');
                any = true;
            }
            if (*q == '.') {
                ++q;
                while (*q >= '0' && *q <= '9') {
                    v += float(*q++ - '0') * scale;
                    scale *= 0.1f;
                    any = true;
                }
            }
            if (any && v >= 0.f && v <= 1.f) {
                userVol = v;
            }
        }
        const char* p = buf;
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') {
            ++p;
        }
        return p[0] == '1' && (p[1] == 0 || p[1] == ' ' || p[1] == '\t' || p[1] == '\r' || p[1] == '\n');
    }
    // ---- click route (enabled-only Button.Press hook) --------------------------------
    // Current main has no active Button.Press hook (Themes::Start is OFF,
    // Ultra relabels native High), so radio installs its own -- but ONLY
    // when enabled. Default OFF installs nothing. Parse is bounded to a
    // single digit 0..9; the pick is applied in the pump, never in Press
    // dispatch. Non-radio buttons go to the original untouched.
    static void ButtonPress(void* button, void* method) {
        __try {
            if (radioEnabled) {
                void* go = GameObjectOf(button);
                void* name = go ? Call(mGetName, go, {}) : nullptr;
                if (StrStarts(name, L"FluxOptR")) {
                    int32_t len = At<int32_t>(name, 0x10);
                    const wchar_t* chars = reinterpret_cast<const wchar_t*>((uintptr_t)name + 0x14);
                    if (len == 9 && chars[8] >= L'0' && chars[8] <= L'9') {
                        radioPendingPick = int(chars[8] - L'0');
                    }
                    return; // our option: no game action attached
                }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
        buttonPressOriginal(button, method);
    }
    static bool InstallClickHook() {
        if (!apiReady || codeSlot != 11) {
            Log("[Radio] click hook unavailable apiReady=%d codeSlot=%d; radio disabled", apiReady, codeSlot);
            return false;
        }
        if (!cButton) {
            void* ui = Image("UnityEngine.UI");
            cButton = ui ? classFromName(ui, "UnityEngine.UI", "Button") : nullptr;
        }
        if (!mGetGameObject || !mGetName) {
            void* core = Image("UnityEngine.CoreModule");
            if (!cObject && core) {
                cObject = classFromName(core, "UnityEngine", "Object");
            }
            if (!cComponent && core) {
                cComponent = classFromName(core, "UnityEngine", "Component");
            }
            if (!mGetGameObject) {
                mGetGameObject = Method(cComponent, "get_gameObject", 0);
            }
            if (!mGetName) {
                mGetName = Method(cObject, "get_name", 0);
            }
        }
        if (!cButton || !mGetGameObject || !mGetName) {
            Log("[Radio] click hook resolution incomplete; radio disabled");
            return false;
        }
        bool ok = HookMethod(Method(cButton, "Press", 0), reinterpret_cast<void*>(ButtonPress),
                             reinterpret_cast<void**>(&buttonPressOriginal), "Radio Button.Press");
        Log("[Radio] click hook %s", ok ? "installed" : "failed; radio disabled");
        return ok;
    }

    // Called once from Patches::Send() after TextFix::Start(). Disabled:
    // cheap env/file read only, no resolution/hooks/loading-path work.
    // Enabled: also installs the Button.Press click hook above.
    static void Start() {
        static volatile LONG started = 0;
        if (InterlockedCompareExchange(&started, 1, 0) != 0) {
            return;
        }
        __try {
            if (EnvIsOne("FLUXREC_DISABLE_RADIO")) {
                Log("[Radio] disabled by FLUXREC_DISABLE_RADIO");
                return;
            }
            bool byEnv = EnvIsOne("FLUXREC_ENABLE_RADIO");
            bool byFile = ReadRadioFile();
            // Default ON for owner test: no radio.txt/env needed.
            // FLUXREC_DISABLE_RADIO=1 above remains the hard kill switch.
            enabled = true;
            radioEnabled = true;
            radioPump = &Pump;
            EnsureBackgroundPump();
            radioBuildCard = nullptr; // native prop only; no Settings card
            radioClearCard = &ClearCard;
            radioSceneReset = &ResetSceneState;
            Log("[Radio] enabled by %s (vol=%.2f); NATIVE Radio prop tracks 42-50, "
                "probe+extension in pump, audio resolves on first station",
                byEnv ? "FLUXREC_ENABLE_RADIO" : (byFile ? "radio.txt" : "default"), userVol);
            if (EnvIsOne("FLUXREC_DISABLE_ULTRA")) {
                Log("[Radio] WARNING FLUXREC_DISABLE_ULTRA=1: no pump route, "
                    "radio cannot run");
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            enabled = false;
            radioEnabled = false;
            radioPump = nullptr;
            radioBuildCard = nullptr;
            radioClearCard = nullptr;
            radioSceneReset = nullptr;
            Log("[Radio] startup fault; radio disabled");
        }
    }
}
