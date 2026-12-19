# Native cellular publication (#9 / #51)

The native publisher binds the authenticated Android active-data subscription
lifetime to CoreTelephony descriptor/context objects. It preserves native iOS
consumers and rendering. Native status bar, Control Center and Settings acceptance
are separate, still unverified, device results. The ordinary boot policy stays
unchanged until the release owner enables the independent opt-in.

## Production path

`PacketRegistration` -> dated IDPS -> `sensors::active_line` -> entitled
`net.idroid.cellular` -> `dev.idroid.cellular` -> authenticated `subscribe.c` ->
`IDroidCTService` -> `com.apple.commcenter.coretelephony.xpc`.

The new `idroid-ctservice` executable reuses the existing provider/transport. It
exports the runtime's `CTXPCServiceInterface` and sends lifecycle invalidations
through `CoreTelephonyClientDelegateProxyInterface`. The service validates its
selected handler ABIs before accepting connections.

| Native request | Production reply |
| --- | --- |
| `getDescriptorsForDomain:completion:` with domain 1 | Native `CTServiceDescriptorContainer` for the live real source |
| `getCurrentDataSubscriptionContext:` | The canonical native context for that descriptor |
| `getCurrentDataServiceDescriptor:` | That same live descriptor |
| `getSubscriptionInfo:` | Native `CTXPCServiceSubscriptionInfo` containing only the live source context; validity and other SIM classifications stay unset |
| `getStewieSupport:` | `ENOTSUP`; no claimed satellite capability |
| `registerForNotifications:completion:` | Registers the accepted peer for lifecycle invalidations |
| `sendRequest:completionHandler:` / native `CTXPCGetRadioAccessTechnologyRequest` | Native request model dispatch to the context-scoped read handler; real known LTE/NR, otherwise `ENODATA` |
| `getDataStatus:completion:` | `ESTALE` for a retired context; otherwise `ENODATA` because attachment/roaming are unknown |

The descriptor's instance is a bridge-local opaque routing ordinal, not a
physical SIM slot, Android subscription ID or equipment identity. Its process
incarnation starts at a random positive ordinal, then allocates without reuse.
CT's own `contextWithServiceDescriptor:` and
`descriptorWithSubscriptionContext:` must roundtrip before any object is
published. The native UUID is a local routing key, never an ICCID, IMEI, account
or claimed Apple hardware UUID. No private ivars are patched.

Same-lease heartbeats keep the binding, including when PS is unregistered.
A local lease epoch is independent of the registration observation; it is not
added to the wire. A renewal sampled before the old deadline remains valid
when the owner processes it after that deadline. Once a read/timer has retired
the context, a newer valid renewal receives a new identity, and the old
context stays invalid. Replacement revokes the old binding
before creating the new one. Every read rechecks the source deadline and lease;
a 100ms timer also withdraws expired bindings in an idle service. A closed
transport session stays closed. Retired activations and old samples are rejected,
including the positive half replayed after withdrawal at the same sample time.
A new authenticated session receives a new local identity.

`subscriptionInfoDidChange` and `activeSubscriptionsDidChange` invalidate the
native consumer's cached view on binding/revocation and observed RAT or
registration changes within the same lease. These carry no SIM,
carrier, signal or attachment assertions. They are ordered on one service queue;
a reply already sent can still be in transit. Anonymous delegate delivery is
not a claim that SpringBoard acknowledged revocation.

## Unknown observations and excluded operations

The source supplies a real active-data subscription lifetime, dated PS/WWAN
registration and, when measured, LTE/NR. It supplies no carrier, signal strength,
SIM properties, phone number, account, roaming or data attachment. Routing
context constructors are used only for their identity, with no setters claiming
these properties. A complete `CTDataStatus` would encode unsupported booleans as
facts, so it is returned as unavailable. No label, signal bars, SystemStatus
override, write-success fallback, account, baseband, root request or radio control
is added. The old external service selector
`copyRadioAccessTechnology:completion:` is absent in this runtime. The actual
client uses `sendRequest:completionHandler:` with a native
`CTXPCGetRadioAccessTechnologyRequest`; the native request model dispatches to
our context-scoped handler and builds its own response. This path is executed
by the installed-firmware regression, rather than inferring support from the
legacy selector. Unknown request methods remain errors.

The runtime protocol contains operations that this bridge does not implement.
For one of these direct NSXPC calls, the receiver uses the protocol's actual
method signature for Objective-C forwarding and invalidates only that call's
connection. The client receives a transport error; the daemon and other
connections remain alive. It does not guess an arbitrary reply-block ABI or
report success for an unsupported operation. Non-protocol programming errors
retain the normal Objective-C exception behavior.

## Reversible activation

The signed program is built by `scripts/build-cellular.sh`, archived by the
existing Xcode APK job, packaged under `assets/daemons/` and installed into
`/usr/libexec` by `GuestFiles`. For a matching prepared phone root, before a
planned unified-package boot:

```sh
fwprep job -root ROOT -ct-native
```

This records `private/var/db/idroid/ct-native.enabled` and adds only the on-demand
`dev.idroid.cellular.native` job. It requires both the real provider and the
native executable. An existing owner of the CT Mach service takes precedence.
Original services, Wi-Fi, CommCenter/baseband exclusion and non-phone policies
are retained. It does not implicitly enable the independent raw receiver.

```sh
fwprep job -root ROOT -no-ct-native
```

Opt-out reconciles the live job table before unrelated maintenance that can
fail. Both native and raw executables check their own regular-file opt-in
before creating a listener or subscribing, so a stale cached job cannot undo
an opt-out. The next planned boot withdraws this job without removing the
provider or the raw opt-in. Editing an offline root is not proof that a running daemon exited.

## Actions checks and actual device boundary

`tests/guest/ctpublish.m` compiles the actual production service into its test,
using the installed firmware's real model classes/protocols, anonymous NSXPC and
`CoreTelephonyClient`. No system service name or user subscription is used by
the test. A real `CoreTelephonyClient` discovers the descriptor and reads known
RAT through the native request model with that context. It verifies
container/context transport, canonical conversion,
heartbeat identity, ordered replacement, retired context, explicit no-service,
loss, reconnect, timeout and stale replay. Only selectors, counts and fixed
verdicts are logged. It is not a device UI test. The guest cache includes the
production module so a changed implementation forces a fresh binary.

The first unified `b97f047d` native opt-in boot exposed missing
`getSubscriptionInfo:` and `getStewieSupport:` handlers: actual system requests
raised `NSInvalidArgumentException` and restarted the daemon. This is a device
failure, not native UI acceptance. `ctreject` replays both selectors plus an
unimplemented protocol selector over actual anonymous NSXPC, requiring honest
errors and a surviving second client. Actions also compiles the same test with
the previous production receiver and requires each separate call to fail with
its exact unrecognized selector. `ctpublish` checks that subscription info
roundtrips the real leased context and becomes unavailable after withdrawal.
These firmware checks do not replace a new unified device boot.

`TestCellularNativeOptIn`/`Flags` exercise defaults, opt-in/out, existing-owner
preservation, provider/program prerequisites, raw coexistence, Wi-Fi, non-phone
identity and project-only cache rejection. Existing raw/transport regressions
remain in place. `TestCellularNativeOptOutOnUnrelatedFailure` also checks both
independent opt-outs across a real `disabled.plist` read failure. The runner
requires both the producer's zero exit and its `done` verdict; a missing legacy
radio selector is an explicit skip. New results are recorded at the tested head, not inferred from
older #51 Xcode/guest successes. At `3f41b9e6`, Test `50014638117` executed
37 installed-firmware assertions and APK `50014637901` succeeded. The review
regression at `46611d2c` then reproduced two renewal gaps in the production
owner. Later heads must pass those additional cases before delivery; the
37-assertion result alone is not their validation. The review-fix head
`50a54a27` then passed full Test `50022390306`: installed-firmware guest
`154200416186` executed 57 assertions, including both previously red renewal
cases, same-lease state notifications, disabled native entry and observer
renewal reconciliation. Xcode and ARM64 checks passed on that head as well.
Subsequent base synchronization preserves those CT production/test blobs;
its combined build/CI is tracked on the PR.

The older `ctnative` test is a negative control: the real native info reader
requests domain-1 descriptors, and its unavailable-owner control returns
`ENODATA`. The separate unscoped internet-data request can be rejected by the
native client with `ENODEV` before reaching the service. Neither control counts
as new production publication or three-surface acceptance.

For the one unified device package, record source SHA, component/archive
inclusion and independent opt-in. Observe natural registration, loss, recovery
and an independently confirmed same-RAT replacement on each native surface.
Missing events and Wi-Fi-obscured indicators remain unverified. Do not change
radio state/permissions or collect identifiers to manufacture a sample.

## Interface provenance

This is an independent implementation using public interface declarations:
Barnabe Jouanard's [iDroid #2419 at 30eb288d](https://github.com/tiann/iDroid/tree/30eb288dc0e6ed37a53bb2e6f03335dc32b68613/guest/telephony), and
[CellularInfo at 9a8cf71b](https://github.com/DevelopCubeLab/CellularInfo/tree/9a8cf71ba5d1dfbb9c996f924ecaefc368d06250/CellularInfo/Head).
No modem/SIM implementation, synthetic identity, framework implementation or
firmware content is imported. The factory/container/selector assumptions are
checked against the actual installed-firmware runtime in Actions.

## Separate raw ingress

`-ct-status` / `-no-ct-status` still control only
`com.apple.commcenter.xpc` via `idroid-cellular --native-ps-status`.
`kGetDataStatus` and `kRegistrationGetProperty` return only real known RAT, or
`NONE` for explicit PS-unregistered; withdrawn/unknown sources return `ENODATA`.
That raw path is distinct from native descriptor/context publication and cannot
stand in for system-consumer or native UI acceptance.

### Current-data subscription callbacks (follow-up to PR288)

The delegate-proxy protocol can carry `currentDataServiceDescriptorChanged:`
(public declaration: DevelopCubeLab/CellularInfo at9a8cf71b,
`CoreTelephonyClientDataDelegateInternal.h`). Before sending, the producer
checks this exact selector in the installed proxy protocol and requires the
object-argument/void ABI. It sends only the current source lease's existing
native descriptor, or nil after withdrawal. This conveys no SIM, carrier,
attachment or signal observation and overrides no device capability.

Registration seeds only the newly subscribed connection. It first expires an
old lease, notifying pre-existing peers of loss, so a late subscriber never
receives a stale descriptor. Changed leases deliver old/nil/new in order;
unchanged heartbeats remain silent. The installed-firmware `ctpublish` checks
real NSXPC callbacks to two peers, replay fences, reconnect and registration
after expiry. It also requires the unmodified native client's no-argument
context/descriptor and public network-info path to accept the publication;
code compilation alone is not that acceptance. An exact prior-production
receiver must fail the callback-only regression before the candidate is
accepted. All native device UI surfaces remain separate release-window checks.
