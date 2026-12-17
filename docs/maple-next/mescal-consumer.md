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

The shared scratch observation of passive health 200/readiness 503 and the
first synthetic POST returning 503 after a DNS error establishes a service
boundary only. It does not establish Today/Search's first failed request.
The main line owns that DNS investigation and the only device window.

## Cloud-only regression and acceptance

`scripts/test-mescal-consumer.py` compiles the **actual fixed source** twice,
original and patched, with macOS Foundation. Synthetic classes and NSURLProtocol
exercise delayed success/error completion, status 503, empty output, partial
200 plus transport error, rejected input, unknown modes, missing/bad Promise,
changed session/integer ABI, independent activation, repeated activation,
late class loading and the dedicated Music role. The Linux job compiles the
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
