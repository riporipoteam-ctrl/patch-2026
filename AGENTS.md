# Patch 2026 technical guidance

This is the common guide for coding agents and maintainers. `CLAUDE.md` forwards
here. Read README.md, this file and the evidence beside a hook before changing
native behavior. Technical maintenance guidance belongs in this file; README.md
is for installation, configuration and troubleshooting by end users.

## What this is

An injected Windows x64 DLL and standalone injector for Rec Room **20260323.14**.
The patch routes selected client requests to configured compatible services and
restores measured client behaviors after official-service retirement. It does not
modify original client binaries on disk. Preserve original source checkouts and client installations.
Honor workspace deployment restrictions: infrastructure work belongs on development
hosts/resources, never production. No operator backend or RSA key is compiled in.

The current release build has been tested in multiplayer with remote machines.
The maintainer confirms that its redirects and client modifications function
properly in those sessions. Treat this as a tested, playable patch for the
supported client with compatible configured services.

Build validation is not gameplay validation. The multiplayer confirmation comes
from the maintainer's live testing, not compilation or the agent's startup checks.
It does not establish coverage of every feature, mode or server configuration.
Retest affected behavior after changes; do not carry this confirmation forward
automatically to a different build. Earlier investigation notes below describe
the evidence available at that stage, not the current release's playability.

## Build and distribution

Install Visual Studio C++ x64 tools, then use:

```powershell
./format.ps1 -Check
./build.cmd -Package
```

`build.cmd` forwards to `build.ps1`; CI uses the same batch entry point. Resolve
script-relative defaults after parameter binding for Windows PowerShell support.
The script finds C++ tools through
vswhere, initializes x64 tools, compiles MinHook as C and compiles first-party code
with `/W4 /O2 /MT /EHsc /std:c++17`. Explicit compiler inputs define the build.
MinHook is the only vendored dependency; native calls use the measured Unity gates.

Intermediates belong in ignored `x64/Build`; binaries and the archive belong in
`x64/Release`. Root `2026patch.ini`, `RecRoomScreen.bat` and `RecRoomVR.bat` are
distribution templates. Never commit an operator's configured INI as the default.
`-ConfigurationFile <ini>` packages explicit settings; `-TachyonPublicKey <xml>`
inserts only a public key. Packaging rejects private RSA fields before copying
output. Raw captures, credentials, private keys and development artifacts stay out
of Git and release files.

`Patch26Dist.zip` must contain exactly `2026patch.dll`, `Injector.exe`,
`2026patch.ini`, `RecRoomScreen.bat` and `RecRoomVR.bat`. Use the explicit allowlist,
never archive the output directory. Root launchers differ only in
`+forcemode:screen` versus `+forcemode:vr`; keep shared behavior synchronized.
They preflight, start the injector, wait for its readiness event, then start the
game from the installation directory. That event does not establish hook readiness.
Manual launch is also supported: start Injector.exe first, keep it running and
then start RecRoom.exe from the same installation. User-facing prompts must cover
this path as well as the automatic batch launchers.

CI checks formatting and builds/packages the native binaries, then uploads the
five drop-in files flat as artifact `2026Patch-x64`. Releases run only for `v*`
tags: as in recflare/patch-2025, the release job zips those five files by explicit
list into `2026Patch-<tag>-x64.zip` and publishes it with generated notes. Local
`Patch26Dist.zip` has the same contents; keep both allowlists identical. Research/test sources are excluded from this source snapshot.
Earlier automated checks recorded below are completed validation, not the current
CI suite. Keep local investigation tooling outside the published tree.

## Architecture and boot sequence

| File under `2026Patch/src` | Responsibility |
| --- | --- |
| `main.cpp` | DLL lifecycle, startup worker, configuration and fingerprint checks |
| `RR/Patching/Patches.cpp` | Runtime resolution, call gates and hook implementation |
| `RR/Patching/Patches.h` | Initialization contract; no header-defined hook state |
| `RR/Methods.h` | Verified module RVAs and metadata slots |
| `RR/Offsets.h` | Byte displacements grouped by owning object |
| `RR/Config.h`, `RR/NetworkConfig.h` | INI loading, routing/key validation |
| `RR/BuildGuard.h` | Shared immutable three-module fingerprint list |
| `Utils/Logging.h` | Bounded session diagnostics shared with startup |
| `Utils/DesktopCapture.h` | Windows JPEG encoding, capture fallback and diagnostics |
| `Utils/DesktopDuplication.h` | Independent DXGI readback and SDR/HDR resizing |
| `Utils/ScreenShareWire.h` | Verified screen-share byte-array wire encoding |
| `Utils/deps/minhook` | Vendored hook dependency; preserve upstream/license text |

The standalone injector is `Injector/injector.cpp`. Configuration and batch
launchers live at the repository root; this guide owns technical maintenance notes.

DllMain runs under the Windows loader lock. It creates the worker and closes its
handle without waiting. Never move file hashing, INI reads, DNS, waits or hook
installation into DllMain; never join the worker there. The DLL is process-lifetime:
live unloading is unsupported. Detach handling must not join workers or perform
MinHook/GDI+ teardown, particularly during process termination.

The worker resolves the DLL directory, not the process working directory, resets
the log, loads configuration, sets verbosity and checks loaded-module fingerprints.
Missing/truncated DLL paths stop startup. Configuration/fingerprint failures install
no hooks. `Patches::Initialize` then copies settings, resolves dependencies, creates
hooks and applies their queue. A loaded DLL proves only LoadLibrary succeeded;
read `2026patch.log` for initialization status and errors.

## Client identity, module bases and layout

Injector preflight hashes files without loading game DLLs. The patch repeats the
check using each loaded module's on-disk path. All three fingerprints must match:

| Module | SHA-256 |
| --- | --- |
| GameAssembly.dll | `A6D90770CDFDA4043EADB278A16198ED0907C3BA2AC09BC37D06CD4DD22A1D84` |
| Referee.dll | `5868C90A7C67757F3B678AA356CBD933D646C9749E0ACAA31B7DCC9EAEE12EAD` |
| UnityPlayer.dll | `30F4A99C49566B2C5045469B5A39572DD2298ADC31F7FE2BC39D8BB8FC9D75BB` |

These checks authorize the measured build, not unchanged relocated memory pages.
Never disable them to make another version launch. New client support requires
re-deriving native signatures, addresses, fields and runtime invariants.

`Methods::Unity` values use UnityPlayer, `Methods::Referee` values use Referee;
other method groups use GameAssembly. Metadata entries are pointer slots, not
callable methods. `Offsets` entries are field displacements, not module RVAs.
Equal numbers in different owning types are distinct fields: retain the measured
casts/widths. Never apply an address table from another client build. Preserve
obfuscated-symbol mappings and disassembly evidence.

## Injector discovery and early Referee bootstrap

The injector matches unpatched `RecRoom.exe` by its full configured path and skips
processes already containing current/legacy patch DLLs. A path mismatch can leave
it waiting indefinitely; check launch configuration before changing detection.
Attach attempts are serialized by `Local\Patch2026Injector`. The path-derived
readiness event means the injector is watching, not that patch initialization is
complete. Do not launch or terminate unrelated clients during process discovery.

The measured retired-service arena seam is Referee slot `0x6C10858`, dereference
instruction `0x69839D`. The injector checks bytes `41 8B 00` and an initialized
pointer slot before writing. An existing nonzero arena is retained. Otherwise it
allocates a 64 MiB local arena with three channel descriptors at stride `0x1500030`.
Each channel has queues at `+0xA0` and `+0x100040`, lengths `0x80000` and `0x1000000`.
Both capacities are `(length - 0x1C) / 2`: zero lengths underflowed and caused delayed
Referee faults at `0x62BB0B`/`0x216D035`. Prepare all headers before publishing the
arena pointer. The local queues have no service consumer; preserve normal full-queue
handling and do not invent service approval.

LoadLibraryW can be forwarded to another system module. Remote injection resolves
its actual owning module, then applies the function's relative offset to that
module in the target process. An injector-local absolute pointer is not a remote
address contract. Module presence after loading still says nothing about hook readiness.

## Calling IL2CPP and installing hooks

Unity's API table is at `0x1E9D890`. Initialization waits at most five seconds for
the known string-allocator slot, then validates resolved API pointers against the
verified GameAssembly image. The executable gate arena is `0x1981840`, using
32-byte slots with a 60-slot limit. A nonzero slot or exhausted arena fails instead
of overwriting code. Historical schema probes used an overlapping gate range and
must not be loaded alongside the patch.

Gates supply Windows x64 shadow space and forward register arguments only. Hidden
MethodInfo and stack arguments matter: never reuse a function-pointer signature
without checking the native body and caller. Gate allocation is not synchronized;
parallel creation needs a separate synchronization/ABI review. Be sparing with
managed calls, particularly redundant calls for logging, because exceptions may
unwind across native call boundaries.

Capture metadata resolution belongs on the client's attached capture task, not
the unmanaged startup worker. Managed reference replacement must use the verified
IL2CPP write barrier. Strings have length `+0x10` and UTF-16 characters `+0x14`;
bound the count and validate conversion before routing or certificate-scope checks.

Create and queue hooks while resolving dependencies. Apply the queue only after
callback pointers, settings and endpoint preparation are complete. Pre-apply
failure paths uninitialize MinHook; failed apply is reported but is not a guarantee
of transactional rollback. Preserve native signatures and original behavior on
every branch outside the measured override. C++ catch under `/EHsc` does not contain
Windows access violations. Keep callback-specific SEH guards and failure evidence;
do not treat broad C++ catch as pointer validation.

## Network configuration and distinct request paths

The INI mirrors `2025patch.ini` from recflare/patch-2025: one `[config]` section,
with `ApiHost`, `SuppressDuidMismatch`, `EnableTracing` and `VoiceKeyXml` keeping their 2025 names and
meaning and flags spelled true/false (1/0, yes/no, on/off also parse). Settings
without a 2025 counterpart keep their 2026 names in the same section. 2025-only
keys (`PhotonHost`, `PhotonPort`, `EnableConsole`, `BlockDeadHosts`) are ignored: this client's room transport is Tachyon and
its endpoint comes from matchmaking, so the Photon keys have no target. Unlike 2025, invalid values fail
startup instead of falling back, a missing file is not regenerated and the file
is DLL-relative. The earlier `[Network]`/`[ScreenShare]`/`[Logging]` layout is
rejected with a migration message, since it would otherwise apply nothing.

The INI beside the DLL must exist; routing fields can independently be missing or
blank. `ApiHost` redirects the stock HTTP discovery origin `ns.rec.net`, preserving
its suffix. A bare host[:port] replaces only the authority and keeps the request's
scheme, as the 2025 patch does; a full http(s) origin replaces the scheme too.
Discovery supplies other service endpoints. `ServerDomain` scopes
domain-based overrides: equality or a dot-separated subdomain is required, excluding
lookalike suffixes. An empty domain grants no scope. Do not turn protocol identifiers
such as stock discovery hosts or API routes into operator defaults.

`CachedServerDomain` migrates only recognized cached service hosts to the configured
domain, retaining prefixes and ports. Already-current hosts take precedence when
the old domain is a parent of the new one. Keep unrelated URLs unchanged. BestHTTP
Uri replacement uses a fresh native Uri and the write barrier; do not assume every
network stack goes through that hook. Investigate a failing request's actual path
instead of assuming one hook intercepts every network stack.

Mid-session failover (`FailoverHost`, `MidSessionFailover=true` default): launch
routing picks the primary domain once, so if it starts failing after launch the
BestHTTP callback counts consecutive transport/server failures (status -1/0/5xx)
on service-domain candidates and latches process-wide at 3 failures spanning at
least 2 distinct service labels (one worker's 5xx must not split-brain the
session; a status below 400 resets, 4xx neither counts nor resets). Once latched,
`Network::Rewrite(value, true)` sends future candidates and `ns.rec.net`
re-discovery to the single bare `FailoverHost` (outside `ServerDomain`, validated
at startup; path/query/fragment preserved, http/ws upgraded), and budget replay
is skipped for candidates so cached primary responses cannot mask presence or
re-serve primary discovery. img/cdn/ai are excluded from counting and rewriting.
Failed requests are never replayed; the next client action/retry (including a
future `/connect/token` mint) is the first failover request. `Owns()` covers
`FailoverHost` from startup so certificate compatibility applies before the latch.
An already-open SignalR hub socket is not BestHTTP and stays on the primary domain
until the client reconnects; only its next HTTP negotiate moves, so live push may
lag until reconnect/relaunch. Blank `FailoverHost` or `MidSessionFailover=false`
disables all of this. This is code-only until a blocked-primary drill shows the
`[FAILOVER]` log line and failover-host writes succeeding during the block.

Certificate pin bypass applies only to configured service hosts. The native image
verifier receives bytes, not a URL, so `AllowUnsignedImages` is global; do not claim
domain restrictions. Both flags can retain original checks. Paths, query strings
and headers may contain account data and must not be logged.

The room transport endpoint and server ID always come from matchmaking. The
`TachyonHost`/`TachyonServerId` overrides, their `PATCH26_TACHYON_ENDPOINT`
environment override, startup IPv4 resolution and the ConnectRoom MoveNext hook
(`0x9AA42B0`) were removed on 2026-10-12 at the maintainer's request as unneeded;
leftover keys in an INI are ignored. `VoiceKeyXml` replaces only the Tachyon RSA
public key and accepts XML with only Modulus/Exponent. Private RSA fields belong
on the server and are rejected. A configured key also installs the
connected/disconnected/failure observers. Key replacement with matchmaking's
endpoint is under local development testing; prior release validation does not
cover it.

Environment override `PATCH26_TACHYON_PUBLIC_KEY` follows the INI. Any local
tooling that sets it must pass the same environment to injector/client and restore
the caller's value on failure. The shipped launchers use the INI. Do not log the
public-key file or contents.

The historical Photon overlay label is misleading: the observed room path uses
Unity Netcode/LiteNetLib with Tachyon and Dissonance integration. ConnectRoom reads
target room `+0x30`, DTO voice address `+0x40` and server ID `+0x48`; the removed
override wrote the latter two through the write barrier when MoveNext state was -1,
and the measured transport parses the address with IPAddress.Parse (no DNS). Overlay `none`
before room selection is expected. Do not force online state or fake a successful
connection. Photon app IDs alone do not supply approval/key exchange, Netcode
spawn/RPC contracts or voice transport. Keep those backend requirements distinct
from URL rewriting and image/certificate compatibility.

## Restored behavior and deliberately narrow overrides

Friend requests use native `0x953F250` instead of refusal wrapper `0x2065C70`.
Profile action `0x2456CC0` has a separate inlined refusal: replace only None/null
relationship while retaining pending/accept/cancel/unfriend actions. Return the
actual native promise; never manufacture a successful friendship.

FriendImportModel.AddSelectedFriends (`0x26EAE90`) is shared by the sign-up/NUX
and menu controllers. It only constructs a disabled dialog and never reaches the
request wrapper. `selectedAccounts +0xD8` is List<int> (items +0x10, count +0x18),
as verified in its constructor and toggle body. Import dispatches selected IDs
through the native request method with FailedPlatformFriendImport source 1,
retaining the acceptance step. It does not use the direct bulk-add method.
Native JYBCNXVQTDI (`0x9DA2470`) joins the request promises; inherited Then/Error
(`0x9DA3190`/`0x9DA3020`) report actual completion. Callback delegates retain the
model and use the existing Action/Action<string> constructors and signatures;
only their privately allocated code-pointer fields +0x10/+0x18 are replaced.
Success deselects dispatched accounts and invokes OnFriendsImported, which is
DQCNOGDGYBL<int> (`0x54E7FA0`) with the successful count. Its inflated MethodInfo
must be passed because Invoke reads the generic context. Failure preserves native
error feedback (`0x26EC1D0`) and does not fire the completion event. Both use the
native loading cleanup (`0x26EC320`). Import testing needs both entry points,
multiple selections, server rejection and sign-up progression after success.
On 2026-10-10 the maintainer confirmed a successful menu import. The Steam
client log recorded one selected request dispatched and one completed, with no
import fault. This exercised the initial import build. A subsequent metadata
check corrected the delegate type/method slots to the exact Action and
Action<string> callbacks and added pre-dispatch signature checks; that corrected
build was installed afterward and requires another gameplay check. Sign-up,
multiple selections and server rejection remain unverified for this change.

Handshake gesture 4 is also inlined in `0x1E30980`, bypassing request `0x1E2E3C0`.
Both patched paths call receive handler `0x1E2DD90`, preserving ownership, live-hand
checks, midpoint, player identity, roles and communication restrictions. Its
four-argument gate avoids unsupported stack forwarding. Other gestures retain
the full original callback signature. Changes to these paths need two-player
regression testing of delivery and persistence.

Roomie HasNoEnergy `0x2778370` normally selects locomotion-blocking activity 12.
Only a recognized no-credit manager fallback retains local activities; it grants
neither energy balances nor conversation access. Shared wheel getter `0x127D460`
overrides only return site `0x1F99718`, checking availability and no-credit mode.
Keep it noinline: `_ReturnAddress()` restricts the override to the wheel caller.
Changes to these paths need live regression checks of summon/recall, following
and interactions.

Circuit declaration removal `0x114FEB0` skips only before registry `+0x78` exists;
initialized removals/errors stay native. Successful configured-host Test Case
Management writes clear case/run caches `0x9569FE0` and expire plans `0x956AA00`.
Immediate redraw of the current category remains unimplemented.

Desktop capture replaces unsupported System.Drawing behavior at `0x1A03670` with
DXGI Desktop Duplication plus Windows JPEG encoding, with GDI fallback for
unsupported outputs. Preserve selected-monitor bounds, width/quality, aspect
ratio and request-driven timing. Resolve Byte[] metadata on the capture task.
Reuse the independent native D3D device/staging surface; only capture on native
requests. BGRA and HDR scRGB sources resize on the CPU; HDR normalizes Windows
SDR white level and clips highlights for SDR JPEG. Rotated outputs retain GDI.
Recreate duplication after access loss or output changes; never reuse pixels from
another monitor. Native resources live for the process and must not be torn down
under the loader lock. Restore GDI objects and release per-frame streams. Optional
FPS overrides accept 0-60: zero retains native presets and installs no refresh
hook; 1-60 updates both measured preset rates while preserving native adaptive
throttling and unsent-frame backpressure. The Windows JPEG compatibility and
screen-share bulk serialization fixes stay active. Build/install preflight does
not establish live screen-share behavior.

The measured module-scan callback `0x203C270` only performs fatal exit 533223478 and
is replaced.

`SuppressDuidMismatch` (default true, as in 2025; absent also means true) hooks
CheatManager.CheckForDUIDMismatch `0x202CC40` only when enabled. The 2026 map
from the live 20260323.14 capture names it there and matches every verified RVA
in Methods.h. Metadata (Il2CppType byref at bit 29, validated on Int32.TryParse
and Dictionary.TryGetValue) gives instance `bool(out string mismatchedDUID, out
string actualDUID)`, unlike 2025's single out-param. Its entry is prologue-stolen
(`nop; jmp` to a thunk outside the module), the same shape as the already-hooked
HTTP SendRequest/Uri entries. No direct rel32 callers exist in the carved image.
The hook calls the original under SEH for one logged outcome, clears both outs and
returns false; it does not log device IDs. This is a workaround for the 2025-
documented migration hang, not a repair of the stored ID.
Added 2026-10-22: format/package build passed, a Config::Load harness read the
flag as true for the template, the 2025 template and an absent key, false for
false/off, and rejected other text; --check-config verified against the
recflare-2026 client. The hook has not run in a live client yet: confirm a
`[DUID]` log line and launch/Create Account on an affected machine. Other FatalApplicationQuit reasons and ordinary exits remain native.
Native-fault observation records evidence without swallowing faults or changing
Referee control flow. Do not broadly suppress errors to conceal a backend failure.

## Diagnostics, validation and editing conventions

`2026patch.log` is DLL-relative, reset per launch, capped at 1 MiB and serialized
by a shared lock. Default messages cover startup, connection transitions and
failures. `EnableTracing=true` enables routine HTTP/hook diagnostics. Capture emits a first
frame and sampled failures; module-scan/no-credit notices emit once. Never log
credentials, paths/queries/headers, key contents or image bytes.

Use drop-in `Injector.exe --check-install` for read-only installation/configuration
preflight. Formatting/build/package checks verify source and distribution integrity,
not gameplay. Behavior changes need a restarted fingerprinted client and exercise
of the affected path. Record observed signatures/fields and unverified outcomes in
this guide and hook comments. Raw captures and local tooling stay outside the
published tree. Preserve evidence from rejected seams so future work does not
repeat them, while clearly distinguishing historical observations from current tests.

Use four-space indentation, attached braces and left-aligned pointer/reference
types. `format.ps1` covers first-party patch/injector code and excludes deps.
`.clang-format` disables namespace-ending comments. Avoid redundant namespace
labels and line-by-line narration; retain detailed comments on measured behavior,
ABI/layout assumptions, resource ownership, scope and failure handling. Keep
MinHook's license/upstream formatting, blank operator defaults, native FPS defaults
and the explicit five-file distribution boundary intact.


## Recorded verification and investigation evidence

### Current release validation

On 2026-10-09, the maintainer confirmed that the exact release build was tested
in multiplayer with remote machines and that its redirects and client
modifications function properly. This is live multiplayer validation, beyond
the earlier desktop authentication, dorm-entry and startup checks recorded here.
The report does not provide a feature-by-feature checklist; do not invent one
or interpret older, narrower observations as a current multiplayer limitation.

### Earlier development checks

Before development test sources were removed from this snapshot, checks passed
for routing/domain boundaries (including lookalike and nested domains), endpoint
bounds, missing routing fields, truncated INI reads, public/private RSA filtering
and remote key requirements. Actual supported module files were accepted, while
incompatible installations and missing files were rejected. The Windows capture
check decoded 20 JPEG frames, preserved aspect ratio and found no GDI handle leak.
Separate native child processes loaded the actual DLL and verified configuration
and missing-module rejection before hooks. Packaging used the five-file allowlist
with blank operator endpoints/key and FPS zero. These results do not replace
current in-client testing after behavior changes or imply those suites run in CI.

Runtime recovery found 419 assemblies through the Unity IL2CPP table. MethodInfo's
native body pointer is at `+0x58` on this fingerprint. Capture metadata and method
signatures from the running supported client; preserve exact pointer widths,
hidden arguments and observed caller restrictions rather than trusting similarly
named obfuscated types. Raw captures stay local and may contain private material.

An earlier dorm failure returned matchmaking code 8718 (FailedToSpawnPlayer) after
RequestMasterSpawnNewLocalPlayer hit a null reference. Malformed API responses and
missing endpoints can abort boot before spawning; do not suppress downstream
errors and assume a transport socket fixes the service contract.

### Transport fields and approval observations

The connector is `RecRoom.RoomLoading.PhotonClients.TachyonClient` despite its
historical namespace. MoveNext body `0x9AA42B0` (wrapper `0xB090E0`) takes the
offline branch at `0x9AA4A36` if VoiceConnectionInfo is empty. NetcodeImpl
`HVFCFCFDHNM` uses setter `EEYJFFZNJED(bool)` at `0x9A95950`; observation must
forward it rather than force the state.

| Surface | Measured contract |
| --- | --- |
| Match DTO | VoiceConnectionInfo `+0x40`, VoiceServerId `+0x48`, Experiments `+0x50` |
| LiteNetLibTransport | Port `+0x30`, Address `+0x38`; StartClient `0x8BACEE0`, StartServer `0x8BAD270` |
| NetworkManager | StartClient `0xB042E90`, StartHost `0xB043080`, StartServer `0xB043260` |
| Tachyon AuthPayload | AccountId, AccessToken, VerificationBlob, ClientKeyA, ClientIVA, ClientPublicKey |
| ConnectionResponsePayload | Reason, SessionKeyB |
| Dissonance | DissonanceNFGO runs alongside Netcode; these earlier observations did not separately verify live microphone relay |

Earlier local server work completed LiteNetLib protocol 13 and Netcode approval.
Datagrams ended in plaintext marker `11` or Rabbit IV plus marker `2A`. Approval
used JSON DR/KT; session key derivation XORed client key A with server key B.
Client public-key decryption continued the AES-CBC chain from the encrypted token's
last block. These are recorded backend observations, not instructions to install a
different cipher/key in this patch or fabricate approval without the service.

Named message kinds 3/4 carried proxied room events, 5/6 room data. The measured
server-to-client proxied header was int32 sender, byte event, int32 cache index
(reader `0x3D33C10`), then unchanged tagged payload. Isolating rejected messages
within Netcode batches let later requests proceed and the development client enter
the dorm. At that investigation stage, unsupported routing operations remained;
that dorm-entry check alone did not establish arbitrary-room or multiple-client
correctness. See current release validation above for later multiplayer testing.
Dissonance ushort reader `0x32B1F90`
and writer `0x32B3BA0` use big-endian order, unlike the Netcode room wrappers.

### Title-screen timing and screen-share evidence

Address getter `LCNUPQPPZSS` (`0x9A972F0`) obtains the transport through
`PXCIBBOTYOG` (`0x9A97A10`), tests the Unity component and formats its address/port.
Without that component it returns none at `0x9A973BE`; the offline branch is
separate. Native connected `0x9AA2CE0`, disconnected `0x9AA3390` and failure
`0x9AA3470` callbacks represent actual room transport outcomes. A development run
observed configured DNS/key readiness before Play and connected callback afterward,
with account approval and Dissonance handshake/state packets. That individual
development run did not verify multiple-client room state or live microphone
relay; it is historical evidence, not the scope of later release testing.

The shipped System.Drawing bitmap constructor `0xA9BC170` always threw
PlatformNotSupportedException on the observed client. The replacement retained
native capture method `HFPKPTLHCFN.PLWVBUBSAGX`'s monitor/width/JPEG-quality contract.
On 2026-10-10, inspection of the saved supported-client runtime dump also
confirmed unconditional exception construction/throw paths in Image.ctor
(`0xA9BCDC0`), Graphics.FromImage (`0xA9BC3B0`), CopyFromScreen
(`0xA9BC2D0`), ImageCodecInfo.GetImageDecoders (`0xA9BC490`) and Image.Save
(`0xA9BCCE0`). Bitmap.ctor calls Image.ctor directly. This is a compiled
placeholder implementation, not a single runtime platform-check branch;
suppressing its exception cannot supply bitmap, graphics or encoder behavior.
The FPS-disabled local build passed formatting, native packaging and the
Steam installation fingerprint/configuration preflight. Live screen sharing
has not yet been retested for this build.
A live run produced a 1024x576 JPEG from a 2560x1440 display and the development
transport received screen-share event 109. That run did not separately verify
another player's rendered display. At the observed 38 KiB/frame, 10 FPS used roughly 3 Mbps upload
and comparable server egress per viewer; do not treat that estimate as a fixed
bandwidth requirement for other resolutions or quality settings.

### Local screen-share stutter investigation (2026-10-10)

The maintainer reported a brief client stutter on every capture with native FPS
presets. The local replacement used screen StretchBlt with HALFTONE and GdiFlush
on every frame. A standalone 60-frame comparison on the 2560x1440 display at
1024x576, quality 50 measured original mean 25.93 ms (p95 30.42 ms), versus
DXGI mean 3.38 ms (p95 3.69 ms), including JPEG encoding. A subsequent final
validation measured 4.56 ms mean (p95 6.97 ms) versus 25.88 ms original, with
60/60 measured frames using DXGI. This is standalone
wall-clock evidence, not an in-game frame-time trace or proof of eliminated stutter.
The first BGRA-only prototype fell back when the output returned FP16 scRGB;
the final path handles both formats. DuplicateOutput1 with restricted formats
returned DXGI_ERROR_UNSUPPORTED on this machine; retain measured DuplicateOutput.
JPEG decoding/dimensions, bilinear orientation/stride, HDR channel/gamma/white
conversion, resolution/quality changes and stable GDI handle counts passed locally.
Multiple monitors, rotated-display fallback, desktop/mode-change recovery and
another player's rendering still require live regression testing.
Backend transitions and sampled verbose capture/JPEG timings are logged without
pixels. Managed Byte[] creation remains on the client's attached capture task.
The updated local build was installed into the Steam RecRoom folder after the
maintainer closed the client. Existing development INI settings were retained;
installed binaries matched build hashes, and Injector --check-install passed.
The restarted client logged DesktopCapture.WindowsJPEG hook success and all
hooks enabled status=0. Live screen-share frame-time/user-perceived stutter
validation remains pending. No remote changes were published.
The restarted Steam client then exercised screen sharing at 2560x1440 source,
1024-pixel output width and quality 50. The first frame succeeded via GDI after
DXGI_ERROR_WAIT_TIMEOUT during duplication warm-up (58.15 ms capture, 5.75 ms
JPEG). The next backend transition used DXGI successfully (5.34 ms capture/resize,
1.47 ms JPEG). Thus the live hook reaches the faster backend; a cold first
capture can still incur initialization/fallback cost. User-perceived stutter
and another player's rendered display have not yet been confirmed for this build.
The maintainer then confirmed that stutter was reduced, not eliminated. A
follow-up local diagnostic build separates DXGI readback/resize, JPEG encoding,
managed Byte[] allocation/copy and total hook time. Verbose-only receive timing
for DesktopScreenSharingDisplay.NUCNWALGMIP(Byte[]) at 0x16CA010 forwards the
three-register native signature through a Unity gate; its verified body schedules
a delegate and calls ImageConversion.LoadImage(Texture2D,Byte[]) at 0xB4778D0
on the texture at +A8. This receiver measurement includes dispatch/decode/upload,
not unrelated global image operations. Native FPS presets remain untouched.
Formatting/build/package and standalone capture validation passed (60/60 warm
frames used DXGI, with valid JPEGs and stable GDI handle counts). This diagnostic
build is staged locally and has not yet been installed into the running client;
its receive-hook behavior and remaining stutter cause still require live testing.
After explicit restart approval, the diagnostic build was installed into the
Steam folder with an additional backup and the existing INI preserved.
Fingerprint/configuration preflight and installed binary hashes passed. The
restarted client logged DesktopCapture.ReceiveFrameTiming hook status=0 and
all hooks enabled status=0. Diagnostic screen-share samples are pending.
The diagnostic restart exercised live sharing. Sampled steady-state capture
hook totals were 3.46-6.59 ms, with DXGI readback 0.04-1.86 ms, resizing
2.01-2.97 ms, JPEG encoding 1.36-2.40 ms and managed allocation/copy about
0.01 ms. The native receiver measured 2.68-3.06 ms across sampled frames
through receive frame 181 on thread 25384; capture ran on several pool threads.
The cold first frame still took 69.64 ms including metadata/encoder/duplication
initialization and GDI fallback. No sampled diagnostic native faults appeared.
These sparse timings are not a full frame-time trace and do not establish that
the remaining visible hitch is caused by any one stage. The maintainer's
confirmed outcome remains reduced stutter; elimination is not confirmed.
The follow-up 20-second PresentMon capture recorded 2,803 frames on the native
DXGI swap chain: median 6.14 ms, p95 8.85 ms, p99 55.81 ms, maximum 60.90 ms,
with 44 intervals over 20 ms. Long intervals recurred approximately every 0.5 s;
Present itself remained about 0.1 ms. The initial broad WPR CPU/GPU/composition
trace dropped events and is not used as reliable stall evidence. A subsequent
CPU-only trace completed without a lost-event warning. Raw ETW stacks matched
against CPU samples repeatedly place the main thread inside SendChunk
JDHGUYZICKL (16C97B0), via 16C9BE6 / 9A92906 / 9A99087 / 9AD934C /
9AD4601 into Array.GetValueImpl and IL2CPP boxing/reflection/allocation. Sampling
has incomplete stacks in protected runtime trampolines; do not infer timings
from counts of allocation/context-switch stacks as if they were CPU samples.
The generic collection serializer DIJQDPKNCFT (9AD4260) walks IList one byte
at a time. Its native signature is Object, Type, eight-byte FastBufferWriter
handle by value, hidden MethodInfo (four registers). A narrowly scoped bulk
byte-array path runs only inside the native screen-share SendChunk, for the
exact resolved Byte[] class. The first native packet must verify int32 length,
one byte element-code and identical contiguous payload before enabling bulk
copies; mismatches retain the original serializer. Native TryBeginWrite's
unboxed body 3D55BC0 retains buffer growth/capacity behavior (BC8640 is a boxed
adjustor and must not be used on an unboxed writer). WriterHandle Buffer +0,
Position +8, Length +C, Capacity +10, MaxCapacity +14 match WriteBytesSafe
329D830 and Grow B039E60. Bulk copying advances Position exactly as the native
writer; it does not alter outer type markers, routing, packet fragmentation,
reliability or backpressure. TLS scope is restored by SEH finally on exceptions.
The first native serialization remains the compatibility baseline; verification,
live packet delivery and a new frame-time comparison are pending installation.
The bulk build passed formatting/build/package/diff checks and focused wire tests
(empty, all 256 byte values, 38 KiB, 4 MiB, exact/insufficient capacity, negative
position, corrupt length and wire mismatch). It was installed after restarting
only the exact Steam client, with backup steam-bulk-backup-20261010-155205.
Installed binaries matched build hashes; the configured INI hash was unchanged;
Injector --check-install passed. All hooks enabled status=0. Native first-packet
verification succeeded for a 15,376-byte array, element code 5, taking 15.86 ms.
Send chunk 1 took 16.41 ms; subsequent sampled complete serialize/dispatch calls
took 0.05-0.09 ms. Multiple chunks per captured frame explain the previous
roughly 50 ms periodic main-thread cost. Sharing continued through receive frame
91 and send chunk 361 with no observed diagnostic native faults.
The maintainer explicitly confirmed: "Sharing enabled; hitch is gone."
A separate 20-second PresentMon comparison (exclude first/last one second in each
run) measured before: 2,547 frames, median 6.083 ms, p95 8.620 ms, p99 55.810 ms,
40 intervals >20 ms and 27 >40 ms; after: 2,749 frames, median 6.354 ms,
p95 8.057 ms, p99 9.619 ms, 3 intervals >20 ms and 1 >40 ms. The regular
half-second long-frame pattern was removed. The after trace still contains
isolated 22/27/45 ms intervals; do not claim zero unrelated/client-wide hitches
or infer the cause of those isolated events. This validates the reported
repeating capture hitch on this local configuration, not every display/remote
viewer scenario. The initial cold capture still initializes resources and can
fall back to GDI (~70 ms on the capture task); the first outbound array takes
one original serialization for wire verification. Subsequent capture/receive
and chunk dispatch samples are fast. Native FPS, image quality, delivery and
backpressure are preserved. Nothing has been pushed or published remotely.


### Framerate controls restored for local testing (2026-10-10)

At the maintainer's request, the optional FPS configuration, measured preset
fields and Update hook were uncommented. The source INI retains FramesPerSecond=0
and blank operator defaults. The Steam test INI uses the explicitly requested
15 FPS target; native adaptive throttling and unsent-frame backpressure still
apply. Capture and bulk serialization fixes are retained. Formatting, package
build, diff checks, installed binary hashes and Injector --check-install passed.
The Steam client was launched with the updated DLL, and its log confirms
DesktopCapture.RefreshRate status=0, requested refresh=15 FPS and hooks enabled
status=0. Backup: x64/Build/steam-fps-backup-20261010-155707. This establishes
startup, not the delivered sharing rate or live hitch behavior at 15 FPS.
Nothing has been pushed or published.

The maintainer subsequently requested a 60 FPS limit. Configuration validation
and current documentation now accept 0-60, with the source default still zero.
The Steam test target is 60 FPS. Formatting/build/package, diff checks, installed
hashes and preflight passed. The relaunched client logged RefreshRate status=0,
requested refresh=60 FPS and hooks enabled status=0. Backup:
x64/Build/steam-fps60-backup-20261010-160402. Delivered rate and hitch behavior
at this target remain pending live sharing; native throttling/backpressure apply.
All changes remain local and unpublished.


### Publication preparation (2026-10-10)

The maintainer authorized pushing the updated patch to main. The publication
contains DXGI capture with GDI fallback, verified bulk screen-share serialization,
optional verbose timings and the 60 FPS configuration limit. Operator endpoints
and key remain blank in the source template, with native FPS default zero. Final
format/package/diff checks and focused wire/capture validation passed. The capture
validation used DXGI for 60/60 warm frames with stable GDI handles and valid JPEGs.
Prior live testing confirmed removal of the repeating hitch at native presets;
the 60 FPS target has startup confirmation, without separate live-rate validation.
Local test scripts, captures, traces, installed INIs and binaries are excluded.


### 2025-compatible INI layout and Tachyon override removal (2026-10-12)

At the maintainer's request the INI now mirrors recflare/patch-2025's
`2025patch.ini` (`[config]`, `ApiHost`, `EnableTracing`, true/false flags), and
the `TachyonHost`/`TachyonServerId` override path was removed. Formatting and
the package build passed with no compiler warnings. A local harness around
`Config::Load` accepted the source and packaged templates, the unmodified 2025
template and a 2025-style file with Photon keys present (ignored); it rejected
the previous section layout, a non-boolean flag, an `ApiHost` with a path, a
domain mismatch, private RSA fields, FPS 61 and a missing file. A second harness
confirmed that a bare `ApiHost` keeps the request scheme while a full origin
replaces it, and that other hosts are untouched. Windows Defender initially
blocked the fresh local `Injector.exe`; after the maintainer allowed it,
`--check-config` accepted the packaged, 2025 and 2025-style files, rejected the
previous layout, a bad flag and a missing file, and verified the build against
the fingerprinted `C:\Games\recflare-2026` client using the packaged INI.
With the maintainer's approval and the client closed, the DLL and injector were
then installed into `C:\Games\recflare-2026` and its INI converted to `[config]`
with every value preserved (the discovery origin kept verbatim as `ApiHost`).
Installed hashes matched the build and `Injector.exe --check-install` passed.
Backup: x64/Build/recflare-2026-config-backup-20261012-152309. The installed
launchers differ from the repository's and were left as they were. The client
has not been launched: discovery redirection, key import without the ConnectRoom
hook and room entry need a gameplay retest on this build. Nothing has been committed, pushed or published.

### Hardened optional UI/Ultra reconstruction (2026-12-16)

Rebuilt on c17fdd9; the historical 036f636/5a1d7d7/9a90add builds are not
restored wholesale. `UiRuntime.inc` gates optional work on the foreground process
and a non-minimized window. A shared EventSystem.Update hook runs after native
update; it does not mutate hierarchy from CanvasUpdateRegistry or OnEnable.
GCHandle.Alloc(Object) roots every retained Unity wrapper, capped at 256 roots;
missing rooting or scene-unload metadata disables both optional features. This
prevents Alive from reading reclaimed managed wrappers; Alive still checks native
object destruction. Internal_SceneUnloaded takes a four-byte Scene handle and
clears all UI/Ultra caches before releasing roots and forwarding the event. Work
resumes after a two-second cooldown. A fault clears caches/queues and disables
optional work for the process. These newly name-resolved seams/GCHandle calls
require validation on the supported Windows client before release.

UiFix only classifies set_text events. HasTabContext compares event-discovered
Daily/Weekly/Limited labels through at most four ancestors each, with no recursive
TMP enumeration. Its queue and retained hide set each cap at 32 entries; unresolved
hides expire after 20 attempts, one batch per 250 ms. Native callbacks cannot
invalidate queue iteration: batches are drained before processing. Pooled labels
that never call set_text are deliberately not discovered by an OnEnable scan;
verify profile/challenge reopen and cached labels in gameplay.

Ultra clones High after its sibling index, removes cloned Toggle/game controllers,
adds/enables a root Button and corrects CanvasGroup interactability through its own
setter. Local subtree discovery refuses hierarchies exceeding 96 nodes or depth 6.
Stock Button.Press and Toggle.set_isOn events restore native scale before the
stock preset applies; no periodic TMP scan or stock-indicator polling runs.
UltraGraphics=1/0 is saved in the DLL-relative [config] INI. Adaptive spatial
scaling uses ScalableBufferManager.ResizeBuffers at 0.60–1.00, pinned to 1.00
when XRSettings reports active or its API is unavailable; this is not DLSS or temporal reconstruction.
`[Ultra] APIs scaler=1` reports resolved metadata, not proof that a particular
render pipeline uses dynamic resolution. scaler=0 reports knobs-only fallback.
No background-loading-priority, run-in-background or async-upload settings change.
`FLUXREC_DISABLE_UIFIX=1` and `FLUXREC_DISABLE_ULTRA=1` independently disable
subsystem setup before hooks/work are registered. Restart after changing them.

Linux validation: a temporary g++ harness checked the new include syntax against
stubbed platform/IL2CPP declarations, then exercised queue caps/expiry, bounded
ancestor context, focus gating, GC-root dedup/reset, adaptive scale bounds and
fault cache clearing, including down/up scaling and VR/unknown-XR pinning. It does not compile Windows SEH/SDK code or establish ABI,
IL2CPP availability, clone appearance/pressability, pipeline scaling, persistence,
Daily page selection or loading/minimize stability. This sandbox lacks MSVC,
Windows SDK, PowerShell and a Windows Rec Room client; neither the production DLL
nor Injector.exe nor the release package was compiled here. Windows format/build/
package and live regression checks remain necessary. Do not claim the 18% crash
is impossible or carry forward older release gameplay confirmation to this build.


### UI activation discovery repair (2026-12-16)

Windows duo proof run #120 on launcher v1.1.28 reported `[Build] hooks enabled
status=0`, MethodInfo slot 11, `[Ultra] ready=1 selected=0` and `[UiFix] resolve
ui=1 toggle=1` on both players. These logs establish native initialization and
optional consumer setup, not discovery or UI changes. Screenshots still showed
only Low/Medium/High and Limited Time content. Report Card hiding was unproven.
No kill-switch variables were set by that workflow. The installed INI and DLL
hash were not collected, so the exact binary cannot be independently identified
from those logs alone.

The reconstruction above removed the historical 9a90add
TextMeshProUGUI.OnEnable observer. Only set_text remained, losing serialized and
pooled labels that enable without a text write. It also discarded matching events
while unfocused, and dropped Ultra's title after one construction attempt even
if Low/High had not been populated yet. These are source-level activation
regressions consistent with the run; live proof of this repair remains pending.

TextFix now forwards TextMeshProUGUI.OnEnable, then observes only that label's
current text. It shares classification with set_text and Ultra, independently of
Ultra's kill switch. No scene/subtree scanning, hiding, clicking or cloning occurs
inside OnEnable. Both observers require the established owner thread, but retain
matching events while unfocused. The deferred EventSystem.Update pump still
requires foreground focus, the scene cooldown and rooted references. Ultra
retries incomplete construction at most 20 times, one attempt per 250 ms of
eligible pumping; the existing 96-node/depth-6 subtree bounds and clone
parent/sibling, CanvasGroup and Selectable handling remain in place. No historical
unsafe scans were restored. Scene reset and the 256-root/32-hide caps remain;
labels already active before hooks install or surviving an unrelated scene reset
without another enable/text event are still outside discovery coverage.

Startup logs now identify `UI activation-v2` and the on-disk patch DLL SHA-256,
then report effective non-sensitive INI flags (tracing, FPS, DUID suppression,
pinning/image compatibility and UltraGraphics) after successful configuration
load. Optional setup logs the two effective kill switches, owner thread and
activation-hook result. No endpoint, path, key or account data is included. The
hash identifies the on-disk drop-in file at startup, not relocated memory pages.

Linux checks: the complete optional includes and TextFix namespace passed a g++
C++17 syntax harness with stubbed Windows/IL2CPP declarations. Runtime harnesses
passed activation without set_text, unfocused capture/focused mutation, owner
thread rejection, delayed Ultra construction success, 20-attempt expiry, queue
caps, kill-switch parsing, rooting/reset, bounded context, scale bounds and fault
cleanup. A separate stubbed Win32/BCrypt harness passed hash output/termination,
exact comparison and open/read/hash/finalization failure rejection after factoring
the existing hash routine for startup diagnostics. Windows SEH is substituted in
these harnesses; they do not validate the
Windows ABI, metadata availability, actual hierarchy, clone appearance/clicking,
Daily content switching, Report Card hiding or scene/minimize stability. Windows
MSVC format/build/package and a restarted duo regression run remain required.

### Visuals card targeting repair after duo #122 (2026-12-16)

The reopened task reports v1.1.29 duo run #122 loaded the activation-v2 DLL
(SHA-256 `18d689ba07337224574ae99c27e906d6eafff355f878bf51d9a59ebeba6c8cb3`,
412672 bytes), with both optional consumers enabled and activation=1. Repeated
`[Ultra] Graphics Quality card not found` establishes title discovery but failed
card resolution. Challenges/Profile screenshots landed on unrelated pages and
provide no evidence about those features.

Compared with 9a90add, Ultra's new SourceCard checked only the title plus five
parents instead of eight parents. It also used the 96-node/depth-6 SmallTree
preflight before recursive TMP enumeration: any deep decorative branch rejected
the entire candidate, concealing otherwise reachable Low/High labels. These are
source regressions; the run did not capture hierarchy names/counts, so it does
not establish which boundary the real panel exceeded. SourceCard now checks
eight parents with a local breadth-first search, bounded to 256 nodes/255 child
reads, depth 12 and 32 root TMP components per node. It reuses discovered labels
in BuildOption. No global scan is restored; option mutation still retains its
existing SmallTree preflight. First/final failed attempts log each candidate and
parent object name, depth, visited count, cap status and Low/Medium/High hits.
The 20-attempt/focus/scene/rooting boundaries remain.

UiFix's control search now permits the label plus eight parents. An unresolved
Report Card/Limited Time control retries instead of declaring success after
hiding only its text. First/final failures log candidate/parent object names for
control and Daily/Limited context misses. Object-name metadata is resolved even
when Ultra is disabled. The four-level shared-row context guard remains narrow:
there is no live evidence for broadening it across unrelated panels. Discovery
still depends on enable/text events and one retained label per tab category;
these limits are not proven to be the cause of any Challenges/Profile failure.

Linux validation of the actual extracted lookup functions passed deep-decoration,
eight-parent, >96-node, 256-node/depth-12 cap, throttled diagnostics, Button/Toggle
ancestor-boundary and separate-panel context checks. Complete optional includes
and TextFix passed a stubbed C++17 syntax check; changed includes passed clang-format
and git diff --check. These checks do not validate Windows ABI/MSVC packaging or
real hierarchy/clone interaction. A restarted Windows Visuals run must establish
`Ultra option added after High`, visibility and stock/Ultra switching; if lookup
still misses, collect the new candidate lines. Challenges and Profile still need
correctly framed live checks. No rrflux or workflow changes are part of this fix.

### Replace High with Ultra (2026-12-16)

Supersedes the separate Ultra radio/clone behavior recorded above. Ultra no
longer clones High, strips controllers, adds a Button, changes sibling/layout
state, paints stock indicators or intercepts Button/Toggle callbacks. The existing
High label becomes Ultra; native controls retain selection, persistence and
Low/Medium preset application. The old patch INI UltraGraphics key is ignored.
UiFix hiding/Daily behavior is unchanged.

Discovery retains eight ancestors, 256 nodes/255 child reads, depth 12, 32 TMP
components per node and 20 attempts at 250 ms intervals. Both Graphics Quality
and High enable/text events schedule discovery, covering pooled High rewrites
without another title enable. Three distinct native option objects are required
before committing references. The rooted High label is checked every 250 ms;
High is relabelled again, while unrelated pooled text invalidates the cached row.
Only the already identified High label may match Ultra during rediscovery.
Selection is read from a root Unity Toggle when available, otherwise the existing
bounded selected-indicator heuristic. Native active High applies Ultra, including
when first discovered already active; Low/Medium stop reassertion and restore
scale 1. No selected indicator means unknown state, not a fabricated choice.
The last observed native selection survives scene cache invalidation. Startup
with High saved still needs a matching UI enable/text event to discover its state;
no global scan or unverified native quality-index mapping was introduced.

The preset retains the previous Ultra implementation: 8x MSAA, four pixel lights,
150 shadow distance, LOD bias 2, four shadow cascades, forced anisotropic filtering,
texture mip limit 0 and soft particles enabled. Each setter is optional. Desktop
spatial scale starts at 0.85 and adapts in 0.05 steps within 0.60–1.00; VR or unknown
XR state uses 1.00. Available knobs/camera opt-in reassert every two seconds.
These overrides are applied after native High; stock High's numeric settings have
not been captured here, so they must not be described as measured numeric deltas
or guaranteed to be higher in every field. This preserves the existing Ultra
preset rather than inventing another quality level. Logs identify the High label
change, pooled repair and requested preset values, alongside API availability.

Linux validation: current optional includes passed a stubbed C++17 syntax check;
extracted-source harnesses passed bounded discovery/decorative hierarchy cases,
active High/Medium switching, no repeated initial application, pooled relabelling
and unrelated pooled-text rejection. Scale tests verified actual ResizeBuffers
calls, duplicate suppression, VR scale and scaler-failure shutdown. clang-format
and git diff --check passed. These tests substitute Windows/IL2CPP APIs and do not
validate Windows ABI, actual stock hierarchy/indicator recognition, MSVC packaging
or gameplay. A restarted Windows client must still establish Low/Medium/Ultra
visibility, native selection, both diagnostics and effective graphics changes.

### Ultra readback and adaptive performance follow-up (2026-12-16)

The v1.1.31 report says Ultra looked identical to High. The previous implementation
wrote optional setters without checking exceptions/readback, never logged the
native High baseline, reused its own cached scale even after external resets and
only reasserted quality every two seconds. These are source-level gaps; the
report contains no effective-value captures that establish a single runtime cause.
Inspection of the locally saved supported-client metadata found named AA,
pixel-light, shadow-distance, LOD and vsync getter/setters, Application frame-rate
getter/setters, and ScalableBufferManager resize/factor methods. It did NOT find
QualitySettings named shadows/resolution/cascades, anisotropicFiltering,
masterTextureLimit/globalTextureMipmapLimit, softParticles or
realtimeReflectionProbes accessors. The previous feature list overstated what
those optional APIs could change. Absent APIs now log dropped/unavailable and are
never written. Getter acceptance is property evidence, not proof the active
render pipeline uses AA, lighting or scaling. Do not infer a stock High value from
the old Ultra target list.

Ultra logs the observed native High state before its first application, values
after application, quality-level transitions and a ten-second effective snapshot.
Diagnostics cover quality level, every requested quality property, vsync, target
FPS, requested/effective buffer factors, graphics API and frame-time EMA. Missing
properties explicitly have readable=0, rather than invented live values. Readback
uses the existing runtimeInvoke wrapper; managed exceptions, missing getters and
clamped/rejected setters retire that write path for the process. Quality drift is
checked/corrected every 500 ms, including unchanged quality indices and scene
resets. Successful drift messages are throttled to five seconds. A rejected scaler
requests native factors before retiring; missing factors or a >0.04 discrepancy
also retires it. Accepted factors still do not prove physical render-target scaling.
No unverified quality-index mapping or new native ABI/gate was introduced.

Full Ultra targets and temporary pressure tiers (API availability/readback applies):

| Setting | Ultra / tier 0 | tier 1 | tier 2 | tier 3 |
| --- | --- | --- | --- | --- |
| MSAA | 8 | 4 | 2 | 2 |
| Pixel lights | 8 | 4 | 2 | 1 |
| Shadow distance | 300 | 150 | 60 | 30 |
| LOD bias | 4 | 2 | 1.5 | 1 |
| Shadow cascades (absent in saved metadata) | 4 | 4 | 2 | 2 |

Other optional targets are shadows All (2), VeryHigh shadow resolution (3), forced
anisotropic filtering (2), mip limit 0, soft particles and realtime probes on.
These seven named APIs are absent in the saved metadata, so diagnostics must not
claim they were applied. Vsync=0 and Application.targetFrameRate=-1 remove the
patch's requested caps, subject to driver/VR/runtime policy. This cannot guarantee
tear-free presentation; portable VRR control was not introduced. Pacing overrides
are restored on leaving Ultra only if still equal to the patch's own targets;
native Low/Medium retains ownership of other quality knobs.

Reported graphics memory is only a capacity hint, not a vendor/speed detector.
At <=2048 MiB start at 0.65/floor 0.45, <=4096 MiB at 0.75/0.50, otherwise or
unknown at 0.85/0.60. Every 500 ms the controller uses the EventSystem frame-time
EMA. Two samples above 19.2 ms lower scale by 0.10; at the floor, without a scaler,
in VR or above 33.3 ms, sustained pressure also raises the cheaper effect tier,
with a two-second minimum interval. Two samples below 16.8 ms restore tiers first,
then raise scale by 0.10 toward 1.00. The hysteresis band keeps targets stable.
VR/unknown XR state keeps physical scale 1.00 while still allowing effect tiers.
This is a frame-time proxy, not measured GPU headroom: CPU limits/driver caps may
also affect it. FrameTimingManager exists in metadata, but no unverified struct
layout/managed-array allocation ABI was added to read it. No temporal upscaler,
sharpening shader, frame generation, DLSS or display-resolution change is present.
Only Camera.main opts in to dynamic resolution; screen-space overlay UI is not
explicitly reduced, but custom camera/world UI and real pipeline scaling require
live proof. There is no fallback that reduces the whole window and blurs its UI.

No new scene scans were added. Existing label/stock selection discovery remains
bounded and runs on deferred intervals. The per-frame controller uses only clock
reads/arithmetic, without enumerations, native heap allocation or managed boxing.
The 250/500 ms discovery/control/readback paths can allocate managed component
arrays/boxed values through the existing runtimeInvoke helper; do not describe the
entire feature as allocation-free. UiFix/Themes hide/menu code remains unchanged.

Local extracted-source tests cover typed knob calls, property readback/drift,
missing and clamped APIs, scaler acceptance/ignored/failure handling, memory-based
start/floors, VR pinning, sustained-pressure tiers, hysteresis and full Ultra
recovery. A fast-path test observes no managed calls across ordinary frames.
The current optional includes passed the stubbed C++17 syntax harness and formatting.
No MSVC package or live client was run here. In-game differences from stock High,
physical spatial upscale, UI sharpness, GPU-vendor coverage, cap/tearing behavior,
stability and FPS gains remain unverified. The reported ~10x improvement is the
user's observation of an earlier build, not a benchmark of this change. Collect
before/after effective lines plus performance/scale lines in the next duo run.

### Fixed full-quality Ultra correction (2026-12-17)

The maintainer explicitly rejected any Ultra quality reduction. This supersedes
the adaptive performance behavior above: all pressure tiers, scale floors,
GPU-memory heuristics, recovery logic and their state are removed entirely.
There is no substitute adaptive mode outside Ultra. Slow frame time is recorded
only as diagnostic evidence; it cannot affect any quality target or render scale.
Targets are const members, preventing the removed controller from mutating them.

Ultra requests native factors 1.00/1.00 on desktop and VR, without any sub-native
request path, and opts Camera.main out of dynamic resolution. Both flags/factors
are reasserted on the existing 500 ms drift timer, including scene changes.
Camera references use the existing bounded GC roots; prior camera state is
restored when switching cameras or leaving Ultra, if the flag is still owned by
the patch. Scene cache clearing drops the camera before releasing roots. Missing
camera/resize APIs remain optional and diagnosed; accepted property values still
do not establish the active renderer's physical output or support an absolute
claim about external engine/driver behavior between observations.

Fixed targets are MSAA 8, pixel lights 8, shadow distance 300, LOD bias 4, shadows
All (2), shadow resolution VeryHigh (3), four cascades, forced anisotropic
filtering (2), mip limit 0, soft particles on and realtime reflection probes on.
Two additional safe public-property probes request maximumLODLevel 0 (highest
mesh detail) and billboardsFaceCameraPosition true. Like every quality override,
these require both getter and setter and successful readback; saved metadata does
not expose a maximumLODLevel pair or a billboards setter, so neither is advertised
as a verified live effect. No unverified native offsets, shaders, engine patches
or texture-memory-budget changes were added to bypass stripped APIs. Existing
vsync/FPS targets 0/-1 and their conditional restoration are retained. Low/Medium
keep their native quality callbacks. UiFix hiding and menu behavior is unchanged.

Before/after/periodic effective-value diagnostics remain, now marked
mode=fixed-native. Missing, throwing and clamped API behavior still retires that
write path; the patch never chooses a cheaper fallback. Native-factor readback
and drift detection use a 0.001 tolerance. Settings/pixel realism on the actual
pipeline remain subject to runtime support, not the presence of a named method.

The current optional includes plus TextFix passed the stubbed C++17 syntax check.
The extracted-source harness passed fixed targets/readbacks, missing/clamped APIs,
1,200 frames at simulated 10 FPS without quality degradation, all scale requests
exactly 1.00, external preset/factor/camera drift repair, camera/pacing restoration,
scene-cache clearing and no managed calls on the per-frame fast path. Bounded
hierarchy discovery and formatting/diff checks passed. Windows MSVC packaging,
physical native rendering, visual realism and live scene/menu regressions remain
unverified; no FPS improvement or universal effect availability is claimed.


### Duo #125 routed Challenges and Ultra detection correction (2026-12-17)

Duo #125/v1.1.33 on c757cdb showed Low/Medium/Ultra labels but Medium still
selected; no Ultra application block was observed. This does not establish an
Ultra visual result. The expired Challenges page remained despite a hidden tab.
Its recorded title ancestry is Text - Change Text Here / [Text] Title /
Container / [PageBar] / TopBarContainer - Drop Bars Here / Root /
(ProgressionEvents)(Clone) / Page: (ProgressionEvents)(Clone) / Router.
The title is separate from the shared tab row; never treat its failed tab-context
walk, or a successful button invocation, as a completed navigation.

The title now triggers a separate bounded page-local component lookup (256 nodes,
12 levels, 32 components/node). RRUI.Data.ModelController<T>.model is resolved
through inherited field metadata and checked against the exact model class.
Supported-client metadata/native inspection identifies zero-argument
ProgressionEventsModel.ShowChallengesPage (0x271C0C0) and the alternate
GoToDailyChallengesButtonController.OnButtonClicked (0x289C0B0) as native
navigation paths. No new RVA hook or arbitrary ancestor click is installed.
Discovery has 20 attempts and navigation five requests per page opening.
Only an active Daily Challenges PageBar title plus an inactive old progression
page logs destination confirmation; missing context logs first/final evidence.
The actual Limited Time tab remains hidden with post-write activeSelf checking.

Ultra checks bounded QualitySettings.names (<=64) for a unique High entry and
polls GetQualityLevel before requiring any menu objects. There is no assumed
numeric quality index. If no named level is available, bounded local discovery
uses DynamicRadioButtonModel.get_IsSelected (0xA4345A0), with the previous
indicator fallback retained. Native radio state is read only: no synthetic
selection or persistence writes. Before/after, periodic current-state and
unresolved-selection diagnostics distinguish application from a label change.
The legacy UltraGraphics INI line remains ignored; the explicit diagnostic
environment opt-out is retained.

Optional GraphicsSettings.currentRenderPipeline inspection accepts only exact
UniversalRenderPipelineAsset metadata from Unity.RenderPipelines.Universal.Runtime.
Accessor discovery is capped at 512 declared methods/property lookup. Runtime
getters/setters, boxed types and exception results go through runtimeInvoke.
Quality floors are msaaSampleCount 8, shadowDistance 300, shadowCascadeCount 4,
main/additional shadowmap resolution 4096, maxAdditionalLightsCount 8; soft
shadows, HDR, main/additional shadows, reflection probe blending/box projection,
SRP batcher and camera depth/opaque textures request true only with both accessors.
Biases and additionalLightsRenderingMode are probed/read but preserved: larger
numeric bias or enum values do not imply better quality. renderScale is exactly
1.0; all other quality floors preserve higher live values. Missing accessors,
failed getters and rejected/clamped writes are logged; rejected writes request
rollback to the pre-write value. Each effective value is read back. Native
QualitySettings writes also preserve stronger existing values and request rollback
on a rejected write. There is no frame-pressure reduction or sub-native request.

The shared URP asset has one independent strong GCHandle that survives UI scene
cache resets, avoiding a temporary stock-quality restoration while Ultra stays
active. Asset changes/Ultra exit restore only values still owned by the patch,
then release that root. No asset enumeration or managed call occurs on the
ordinary per-frame maintenance path; checks run on the existing slow timer.
Saved metadata exposes most URP accessors, but not the requested
supportsCameraOpaqueTexture pair. Stripped native QualitySettings shadows,
resolution, cascades, anisotropic filtering, mip limit, soft particles, realtime
probes, maximumLODLevel and billboard setters remain unsupported; URP shadow/probe
properties are separate capabilities, not proof those native APIs work.

Validation: stubbed C++17 syntax for optional includes and TextFix; extracted-source
harnesses for the recorded page hierarchy, request versus destination confirmation,
bounded retries, native selection without UI/nonstandard High index/radio fallback,
pooled labels, bounded hierarchy discovery, URP floors/stronger stock preservation,
missing/throwing/clamped APIs/rollback, drift and owned restoration. Fixed-mode
regression covers 1,200 simulated slow frames, exclusively native scale requests,
camera/pacing restoration and no managed calls on ordinary frames. Formatting and
diff checks passed. These checks do not validate MSVC packaging, live Daily
navigation, real radio interaction, effective URP rendering, scene stability,
visual realism or GPU performance. The next restarted-client run must verify
those outcomes; no live screenshots or measured improvements are claimed here.

### Duo #126 quality mapping and UI follow-up (2026-12-17)

Run #126 at 612f7f4 did not validate any of the requested UI outcomes. Its log
reported four engine quality levels, current index 2, but never printed their
names. Medium stayed selected in the supplied Low-hover screenshot. A subsequent
black HUD frame is not evidence of a successful quality change. No native quality
click callback was instrumented in that build, so missed input versus a rejected
native click cannot be distinguished retrospectively.

Saved supported-client code provides the actual mapping contract: settings
implementations at 0x1087045-0x108713F and 0x1094026-0x1094173 stringify
RecRoomQualitySetting, search QualitySettings.names for that string, and pass the
matched array index to SetQualityLevel. The enum's top desktop preset is named
Ultra, not High. Discovery now searches that native enum spelling, logs every
name/index and the current level, and retries an unavailable/empty names list.
It does not assume index 3 from array length 4. The exact numeric index still
needs the next run's name dump; #126 alone did not measure it.

The menu uses GraphicsQualityToggleImpl, not DynamicRadioButtonModel. Its
OnModelChanged (0x21FAA00) and OnButtonClicked (0x21FA950) read SettingsModel at
+0x10; the desktop mapping getter ZIQSHKWGPXM (0x1537360) reads +0x5C. Local
option discovery validates this exact controller/model class, logs all three
serialized enum mappings, matches the High controller's enum name to engine
names, and can read SettingsModel.get_QualitySetting directly. A forwarding hook
logs receipt of each native click, the mapping, before/after settings, engine
level, native hardware override and platform support. It neither synthesizes a
second click nor bypasses the native restriction. Existing labels, raycasts and
native persistence remain owned by the client. Ultra still has no quality or
resolution lowering.

Harness interaction for the supplied 1920x1080 client layout: keep Visuals open,
focus the client, move to the visible option row/radio, wait 500 ms, hold left
button for 500 ms, release, then wait at least 3 seconds. Re-detect coordinates
from a fresh screenshot before each attempt and stop if the menu disappears.
At #126's layout the radio centers were Low (302,421), Medium (750,421), Ultra
(1200,421). These are client coordinates, not desktop coordinates. Capture the
orange selected ring AND native click/settings/engine logs. No Apply button is
called by the measured GraphicsQualityToggleImpl callback. Hover alone does not
establish either down/up delivery or native callback execution. The sustained
input recommendation is not yet a proven fix for #126's failed clicks.

ProgressionEventsModel.ShowChallengesPage accepted invocation but left the old
page visible in #126. Redirect now uses the actual watch entry point
RecRoom.Core.WatchUI.get_Local / ShowDailyChallenges (0x19A7FB0), which prepares
the watch and selects the native legacy or RRUI Daily flow. It requests at most
five times, with a final unconfirmed diagnostic. Confirmation requires active
Daily Challenges title and inactive ProgressionEvents; legacy flow additionally
uses an observed active DailyChallengeViewModel, rather than requiring an RRUI
PageBar on a legacy page. A screenshot is still required to prove displayed
content and absence of Limited Time. Callback return alone remains insufficient.

The supplied Profile screenshot retains Friends/Subscribers counts while its
header is blank. P1's full patch log contains no report-card hiding event, and no
optional UI fault. It therefore does not establish that hiding caused the blank
header. Home's black frame likewise has no proven patch cause. Hide matching is
now exact Get Report Card, stops before page/router/PageBar boundaries, walks at
most three parents, and rechecks a cached label's current action before retaining
ownership of a pooled control. This prevents stale hides from following a reused
label into another action; it does not claim to repair unobserved backend/data
loading failures. Client Diagnostics/Player.log, page hierarchy and a restarted
client regression are still needed for both blank-page diagnoses.

Local validation: stubbed C++17 syntax for current optional UI/Ultra code; native
enum selection (including nonordinal engine indices and delayed initialization);
recorded Challenges hierarchy, bounded watch requests and request/arrival
separation; legacy content confirmation; URP failure/rollback/restoration and
fixed-quality 1,200 slow-frame regression; formatting and diff checks. No Windows
build, live menu input, Daily navigation, Profile rendering, Home transition or
visual Ultra result was verified in this Linux sandbox.
