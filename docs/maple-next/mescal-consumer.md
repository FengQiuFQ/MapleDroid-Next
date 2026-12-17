# Native Mescal request completion

The fixed source is `akshaynexus/OneiOS@8e4f942efdbedd21ca0b25b6224dae0656f706f8`.
Its `tools/sapd/compat/OneiOSAppleID.mm` only installs the SSV SAP signing entry points.
The public OneiOS `tools/oneios-tool/crates/oneios-tool/src/build_sapd.rs` and
`docs/sapd.md` identify a different asynchronous consumer in AppleMediaServices:

| Selector | Return and argument contract | This change |
| --- | --- | --- |
| `-[AMSMescalSession signData:bag:]` | Promise, opaque data and bag objects | Actual HTTP `/sign` completion resolves the mutable Promise |
| `+[AMSMescal signaturePromiseFromData:type:bag:]` | Promise, data, **NSInteger**, bag | Only the public SAP caller mode `1` delegates here; other modes use the original class entry |
| `-[SSVFairPlaySAPSession signData:completionBlock:]` | Existing callback | Kept; a transport error wins over a partial HTTP 200 body |

The session/high-level selector names and parameter shapes are interface facts,
also visible at `oosexgang/hakios-xnu-kernel@507298ae8c0966ebb06f6e0c8b746d1520903687`
in `components/apple-id/src/inject_mescal.m`. Its implementation is not copied.
That tree's README and NOTICE disagree on the licensing of injected libraries;
no HakiOS source or binary is added. The implementation here is independently
written as a change to the BSD-2-Clause-Patent OneiOS file; existing BSD and MIT
attributions remain intact. No account state, readiness result, signature, user
agent or remote response is invented.

## Actual build and call path

`scripts/store-components/sapd-reject-incomplete-body.patch` retains its historical
name and existing MIT HTTP hunks, and now also carries the BSD native consumer
hunk. This deliberately uses the production source patch that the builder
already applies and records by SHA-256; there is no second, uncalled consumer or
renamed replacement dylib. The unrelated original HTTP tests still apply the
whole exact source bundle and retain their original red controls.

At Next `d63bf543c7b656847e390afd3e83936c24986012`, the path is:

1. `build-store-components.py::build` exports the fixed public source and applies
   that patch to `source_snapshot` before any component is compiled.
2. `build_appleid(source_snapshot, kit)` compiles/signs the actual modified
   `OneiOSAppleID.mm`, preserves the constructor, includes original source and
   the exact patch in corresponding source, and records the resulting digest.
3. The existing constructor/dyld image callback activates the store role. Its
   real `oneios_appleid_activate_store_signing` now installs each compatible
   Mescal method independently, including classes loaded after the constructor.
4. A supported call returns the actual native `AMSMutablePromise` immediately.
   The existing 20-second NSURLSession request alone supplies its signature or
   NSError. HTTP errors, empty responses and transport errors complete with an
   error. They do not restart native signing. Invalid data, unknown modes or a
   missing/incompatible Promise preserve the original call and arguments.

The production loader adds only Music to its existing AppleID target helper.
No changes to the builder, its workflow, APK packaging, GuestFiles, service
registration or protected paths are part of this PR.
The existing #279 packaging will pick up the changed actual library when the
release owner builds the next unified candidate.

## Scope and remaining runtime boundary

A file named `libhakios-mescal.dylib` is not itself required for these two ABI
entry points: this implementation lives in the already deployed
`liboneios-appleid.dylib`. A file name also does not prove equivalent behavior.
`libhakios-store.dylib` contains additional Store behaviors that are not all in
OneiOSAppleID; this patch does not assert their necessity or equivalence and
ships no empty library. Signed-out catalogue success still needs a real page
and a terminal request result on the same candidate.

The current OneiOS store-role list covers AppStore/appstored/itunesstored and
associated existing targets. Music receives a separate **Mescal-only role** and
uses the same real deployed library via the existing opt-in injection gate.
It does not gain account/keychain/bag/User-Agent/device-type overrides. Other
processes, including MusicWidgets and Weather, retain their existing roles and
loader behavior. The original dyld callback installs compatible methods even
when AppleMediaServices loads later. No mode other than the public SAP class
mode `1`, Mescal initialization/readiness override, Unix selector provider,
account login, acquisition, download or protected playback is accepted here.
HTTP SAP `/sign`, OneiOS IOKit and Next's Unix relay remain separate protocols.

The deployed b97 service has since completed a real synthetic 46-byte request:
HTTP 200, 501 response bytes, 10.734 seconds, followed by readiness 200. Its
library was mapped in six processes. A subsequent ordinary-mode AppStore visit
still showed only a loading screen after about 32 seconds. These are separate
service and page observations; neither identifies a native request's terminal.

## Opt-in native request events

The production source patch now connects a numeric observer to the two Mescal
entry points above, their real NSURLSession completion and the **return value**
of `finishWithResult:` or `finishWithError:`. It uses the existing explicit
`OS_ACTIVITY_DT_MODE=1` switch and is silent otherwise. It creates no request,
timer, retry, readiness override or success result. Request bytes, signature
bytes, URLs, account objects, bag contents, error descriptions, userInfo and
unrecognized error domain strings are never serialized.

The existing narrow launch arguments are:

```text
--log trap --only AppStore,appstored,appstored.real,itunesstored,amsaccountsd,Music --guest-env OS_ACTIVITY_DT_MODE=1
```

`--only` takes a comma-separated list. This requires the next rebuilt consumer;
the installed b97 library does not emit these events. The release owner controls
the single device window and restores the normal launch arguments afterward.
Do not export a complete trap/os_activity log: unrelated native logging may
contain other data. Within the existing UID-scoped collector, retain only the
literal `store-mescal` marker followed by exactly twelve bounded decimal fields.
For the stderr mirror, the final newline may appear as `.`; remove only that
delimiter. Drop the surrounding kernel prefix before writing the numeric record.
Keep the collector's existing process-continuity buckets; role and sequence
alone do not distinguish two processes or a restart.

```text
store-mescal VERSION ROLE ENTRY PHASE SEQ INPUT STATUS DOMAIN CODE ELAPSED OUTPUT ACCEPTED
```

| Field | Meaning |
| --- | --- |
| VERSION | `1` |
| ROLE | `1` AppStore, `2` appstored/appstored.real, `3` itunesstored, `4` Music, `5` amsaccountsd; every other process is silent |
| ENTRY | `1` session selector, `2` class selector |
| PHASE | `1` actual entry, `2` actual HTTP completion, `3` actual Promise finish returned, `4` original native fallback, `9` budget exhausted |
| SEQ | Process-local request ordinal `1..64`; `65` is the single overflow event |
| INPUT / OUTPUT | Byte lengths only, `0..1048576`; invalid or oversized lengths become `0` |
| STATUS | Actual HTTP status `100..599` at phase 2; `0` when unavailable, including phase 3 |
| DOMAIN | `0` none/unknown, `1` AMSErrorDomain, `2` NSURLErrorDomain, `3` NSCocoaErrorDomain, `4` ASDErrorDomain, `5` the existing OneiOS store error domain |
| CODE | Known-domain error code in `-65535..65535`; unknown domain/code becomes `0`. At phase 4 only: `1` invalid input, `2` missing Promise class, `3` incompatible Promise ABI, `4` allocation returned nil, `5` unsupported class mode |
| ELAPSED | Relative monotonic milliseconds since entry, capped at `600000`; no absolute timestamp |
| ACCEPTED | `-1` before a Promise finish; its actual BOOL result `0` or `1` at phase 3 |

At most 64 requests produce events per process, then one cap event; requests
continue unchanged after the cap. Each event uses one write shorter than 192
bytes and preserves errno, with no write retry. Missing, truncated, capped or
cross-restart groups stay `unknown`. This is not an observation of every Store
request: zero Mescal events does not establish that a page made no request, or
that it needs this signer. An entry without phase 2 identifies only the boundary
before HTTP completion. Phase 2 without phase 3 lacks a returned Promise finish.
Phase 3 with ACCEPTED=1 means the actual Promise accepted its result/error;
it does not mean a page rendered. Record Today/Search/Music structure separately
using the existing same-action acceptance flow. Do not issue a synthetic sign
request before a cold native visit.

## Cloud-only regression and acceptance

`scripts/test-mescal-consumer.py` compiles the **actual fixed source** twice,
original and patched, with macOS Foundation. Synthetic classes and NSURLProtocol
exercise delayed success/error completion, status 503, empty output, partial
200 plus transport error, rejected input, unknown modes, missing/bad Promise,
changed session/integer ABI, independent activation, repeated activation,
late class loading and the dedicated Music role. Additional actual-source
cases check both observed entry points, exact known/unknown errors, cancellation,
HTTP failure, empty response, a rejected Promise finish, native fallback,
concurrent outstanding requests, the process cap and disabled/excluded silence.
The b97 observer control must function normally yet fail the exact missing-event
assertion. This is separate from the four original consumer controls.
The Linux job compiles the
actual production target helper and preserves an original missing-Music
negative control; it does not replace the helper with a mirrored algorithm. Original controls must fail their exact assertions; a
compile failure or unrelated crash is not a valid control. The separate
production step builds and ad-hoc signs the patched arm64e iOS library.
These fixtures are not signatures usable by a service or page acceptance.

The owner reuses `accept135/README.md`: same candidate, stock configuration,
Today, Search first switch, Search submission and Music public catalogue;
1/5/15-second structure classification, process continuity and the existing
anonymous terminal/domain/code only. Unknown remains unknown. No account,
page content, credentials or device operation is used by the cloud tests.
