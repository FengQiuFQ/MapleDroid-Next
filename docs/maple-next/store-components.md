# Public-source Store components

The source-built **component kit** supplies the APK's SAP HTTP service and its
Apple ID compatibility consumer. Refs #10. The kit has no firmware, Apple
assets, account data, keys, certificates, activation state or fabricated
signatures. Component installation is separate from successful Today, Search,
Music or account requests.

## Fixed inputs and source ownership

| Input | Fixed revision | Evidence / license |
| --- | --- | --- |
| `akshaynexus/OneiOS` | `8e4f942efdbedd21ca0b25b6224dae0656f706f8` | `tools/sapd/Cargo.toml`, `tools/sapd/src/`, `LICENSE`: MIT Rust port of ipatool v2.7.0 SAP state machine |
| Unicorn 2.1.4 source archive | SHA-256 `ea8863f095a0136388694e5a6063afd9bb7650e30243dd6251af59c5ce5601f4` | `COPYING`, source file notices; GPL-2.0 library with other per-file notices; statically linked |
| OneiOS iOS Unicorn patch | same OneiOS revision | `tools/sapd/patches/unicorn-ios.patch` |
| `alpersamur3/asoft-hosted` (reference only) | `1fdda34971a6e85e234e20c5048365165d9d9fed` | `sapd/asoft/README.md`, `sapd/asoft/scripts/sapd-ios.sh`, `sapd/asoft/scripts/unicorn-ios.sh`, `LICENSE.OneiOS` |
| `oosexgang/hakios-xnu-kernel` (reference only) | `507298ae8c0966ebb06f6e0c8b746d1520903687` | ASoftware's fixed injection source; README / NOTICE license discrepancy remains unresolved |

No source from the reference-only trees is copied into this repository. The
builder consumes the fixed public OneiOS source and verified Unicorn archive.
Every copy of a built kit includes the original OneiOS notice, Unicorn license,
locked Rust dependency source, exact upstream SAP source, Unicorn archive and
its patch, and this build recipe. The original authors and notices stay intact.

## Reproducible build

Use the `Store public-source components` Actions workflow. It checks out the
exact OneiOS revision, downloads **only public source**, installs the public Rust
iOS target, and runs:

```sh
python3 scripts/build-store-components.py \
  --oneios build/store-source/oneios \
  --unicorn-archive build/store-source/unicorn-2.1.4.tar.gz \
  --output build/store-source-kit
```

The runner needs Xcode's iPhoneOS SDK, CMake, Ninja, patch, Rust/Cargo and codesign.
The builder rejects modified source, a different revision, a bad archive digest,
an existing output directory, an incorrect per-component output architecture or an invalid
signature. Only a completely built and verified output directory is published.
Compilation and corresponding-source packaging use the same private export of
the pinned OneiOS commit and the same copied, digest-verified Unicorn archive;
later checkout or input-archive edits do not change either snapshot.
The manifest records the real executable/dylib SHA-256, CodeDirectory hash, component ABI (arm64 service / arm64e companions)
and intended `/usr/libexec` deployment paths. No hash is synthesized.

The kit also compiles the pinned `OneiOSAppleID.mm` with its original
`OneiOSAppleID.h`, `OneiOSCompatLogic.h` and `AbsintheBag.h` into the actual
`liboneios-appleid.dylib`. Foundation, CoreFoundation, Security and zlib are
linked; the build checks its load constructor, store-signing entry point,
architecture and signature. The complete original source and its
BSD-2-Clause-Patent / MIT attribution are in the corresponding-source archive.
Its SAP consumer uses HTTP `/sign`; it does not become a Next Unix selector
provider. Its account/keychain and optional download hooks are unchanged from
the pinned source. Building it does not establish guest compatibility or
enable it in any process.

This workflow never executes `sapd serve`, `sapd assets fetch`, account operations
or external service requests. The APK workflow calls it to obtain the kit from
the same revision; standalone PR checks do not duplicate that iOS build. A
cache is keyed by the pinned build recipe and every applied source patch.

`scripts/build-apk.sh` packages `sapd-ios` and `liboneios-appleid.dylib` under
`assets/store-runtime/usr/libexec/`, together with a separate source/notice
directory, including the BSD-2-Clause-Patent terms and original attribution.
Packaging requires the kit at `build/store-source-kit`; an SDK-only developer
build without it prints a warning and omits these components. The APK workflow
requires the kit-producing job to succeed before it packages the application.
Before reconciling launchd jobs, `GuestFiles` installs those two
files into an iPhone or iPad guest's `/usr/libexec`. macOS and watchOS guests
retain their existing path. The existing Apple Services installer registers
the service only when its executable and writable home are ready. The HTTP
service needs the request-triggered initialization delta (#277) before this
candidate is shipped; keep that dependency in the same integrated revision.
The public implementation validates its external runtime inputs by size and
SHA-256 and obtains missing inputs only at runtime, outside the APK/repository.
Service readiness, actual constructor loading, a completed native request and
the resulting page must still be checked on that integrated revision.

## HTTP request integrity delta

The kit applies `scripts/store-components/sapd-reject-incomplete-body.patch`
to `tools/sapd/src/service.rs` in the fixed OneiOS export before compiling.
The original MIT implementation reached `/sign` with a truncated body after
EOF. The delta returns HTTP 400 before entering that handler; complete requests,
zero-length bodies, the size limit and existing signer errors keep their paths.
The manifest records the patch SHA-256 and the corresponding-source archive
contains both the original source and the exact applied patch.

Actions compiles the actual HTTP module with a counted, unavailable signer
fixture. A local synthetic TCP half-close reproduces both incomplete-body
failures on the unpatched module, then runs the same checks after patching.
No native signer, Apple inputs or external service is linked or executed by
that fixture. This transport fix is not evidence that Today, Search, Music or
account login has worked, and does not map the missing Unix selector provider.

## Separate runtime modes, not interchangeable libraries

| Component | Public source / mode | Current Next integration boundary |
| --- | --- | --- |
| `sapd-ios` | OneiOS `tools/sapd/`; arm64 Rust + static Unicorn | Built, signed and packaged; installed for iPhone and iPad guests. HTTP `127.0.0.1:8099`, `POST /sign`, `GET /healthz`, `GET /readyz`. Not a FairPlay socket server. |
| `liboneios-fairplay.dylib` | `tools/sapd/fairplay_serve.c`, MIT | MIG failure companion and OneiOS IOKit relay; its unknown request handler still returns `kIOReturnNotReady`. Does not implement Next's Unix framing. Built as arm64e and signed from the real pinned source; not installed or enabled. Its manifest explicitly marks Next Unix compatibility false. |
| `liboneios-location.dylib` | `tools/sapd/compat/OneiOSLocation.mm`, BSD-2-Clause-Patent | Deliberate locationd signer-init failure behavior, not a catalogue consumer. Not part of this Store kit. |
| `liboneios-appleid.dylib` | `tools/sapd/compat/OneiOSAppleID.mm`, BSD-2-Clause-Patent, with attributed MIT store hooks | Actual arm64e compatibility consumer, built and signed with its constructor. Installed at the existing per-process injection path for iOS guests. Uses SAP HTTP for supported store processes; it is not a Next Unix selector provider. Actual loading, account login and catalogue results remain unverified. |
| `liboneios-activation.dylib` | `tools/sapd/compat/OneiOSActivation.mm`, BSD-2-Clause-Patent | Changes activation/fuse answers. Outside the normal-access scope and repository contribution rules; not built or deployed. |
| `libhakios-mescal.dylib`, `libhakios-store.dylib` | HakiOS injection source plus ASoftware patches | Resolve the README/NOTICE license discrepancy and isolate the catalogue-only consumer before porting; do not silently enable account-filter or acquisition behavior. No binary substitution. |

The full #2294 Next integration expects optional libraries under `/usr/libexec`,
not OneiOS's extension directory. It must remain possible for missing libraries
to remain missing. A reference path is not an installed component.

## Next resolver adaptation

The SAP iOS component calls the existing `net.idroid.resolve4` ABI for its
outbound asset and setup requests. The original source selected that path only
for OneiOS's native cache directory; Next uses `/private/var/tmp/sapd-home`.
Using that original path test in Next instead selected libc/mDNS. A real,
isolated guest request returned HTTP 503 with a name-resolution error before
any signer result. This port selects the native resolver for this Next iOS kit
and keeps host-side tools on their system resolver. It does not change DNS
answers, cache failures, or replace TLS verification. Each applied source patch
and its digest travel in the corresponding-source archive and manifest.
The original iOS binary starting and serving health checks is verified; actual
signing, native page and account results need the adapted component on device.

## Actual relay difference

Next's `kernel/fairplay.cpp::try_userspace_relay` uses
`/var/run/idroid-fairplay.sock`, with a 250 ms socket timeout:

```text
request:  u32 selector, u32 input_length, u32 output_capacity, input bytes
response: u32 status,   u32 output_length, output bytes
```

These are native arm64 little-endian words. OneiOS's companion instead opens a
special `FairPlayIOKit` client (type `0x4f4e45`): selector 1 receives
`id, selector, length, bytes`, and selector 2 posts `id, status, length, bytes`.
SAP HTTP signing has neither selector layout. Changing a filename or forwarding
arbitrary selector payloads to `/sign` is not a protocol adapter.

The remaining integration needs a **real, known selector handler** and matching
transport. The pinned companion explicitly marks that handler unimplemented.
This kit does not install a socket responder returning success or default
license data. Transport-only tests would not establish native semantics.

## Remaining delivery gates

1. Build the genuine source kit and inspect its signature/source artifact.
2. Verify the built consumer on the guest, preserving its real error
   propagation and asynchronous completion. Account and acquisition paths
   require their own acceptance; the build does not imply they succeed.
3. Add request-triggered bounded startup/teardown; do not ship the current
   background warm-up loop as a default AlwaysOn service. ASoftware issue 976 is
   an author report of idle CPU load, not a measurement on V2505A.
4. Keep external Apple CoreFP / CommerceKit / CommerceCore / CoreFP.icxs inputs
   outside the repository, source kit and APK. Check the reference's runtime
   input validation/fetch and real request completion independently on-device.
5. Establish the actual FairPlay selector semantics before enabling that relay.
6. On one final candidate, verify signed-out Today, online Search and Music's
   public catalogue separately. Ordinary DNS/HTTPS and a built component do not
   count as a page acceptance result. No account or purchase operation is needed.

## Production relay contract regression

`tests/host/fairplayrelaytest.cpp` invokes the real
`try_userspace_relay` implementation, not a duplicate parser, against a local
Unix listener with synthetic bytes. The cloud fixture pins the production #258
source commit `50757dbc598e2598efa28e590e80f66346774eaa`; the same tests must fail
against the old `dc616af243cf63da1f7887db25eb45172f4a6c50` negative control.
It checks the exact
12-byte request (no id), 8-byte reply header, unchanged error status with no
error-body read, `kIOReturnNoSpace` for an oversized success without reading its
body, disconnect, truncated header/body and silent-peer timeout. No identity
initialization, signing, account or native service is invoked. These transport
checks establish Next's ABI, not a working selector handler: **neither built
binary is a Next Unix relay provider**.
