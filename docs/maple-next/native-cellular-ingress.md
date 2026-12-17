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
| `registerForNotifications:completion:` | Registers the accepted peer for lifecycle invalidations |
| `getDataStatus:completion:` | `ESTALE` for a retired context; otherwise `ENODATA` because attachment/roaming are unknown |

The descriptor's instance is a bridge-local opaque routing ordinal, not a
physical SIM slot, Android subscription ID or equipment identity. Its process
incarnation starts at a random positive ordinal, then allocates without reuse.
CT's own `contextWithServiceDescriptor:` and
`descriptorWithSubscriptionContext:` must roundtrip before any object is
published. The native UUID is a local routing key, never an ICCID, IMEI, account
or claimed Apple hardware UUID. No private ivars are patched.

Same-lifetime heartbeats keep the binding. Replacement revokes the old binding
before creating the new one. Every read rechecks the source deadline and lease;
a 100ms timer also withdraws expired bindings in an idle service. A closed
transport session stays closed. Retired activations and old samples are rejected,
including the positive half replayed after withdrawal at the same sample time.
A new authenticated session receives a new local identity.

`subscriptionInfoDidChange` and `activeSubscriptionsDidChange` invalidate the
native consumer's cached view on binding/revocation. These carry no SIM,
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
is added. The current runtime lacks the reference's old
`copyRadioAccessTechnology:completion:` service selector; it is not silently
registered as a working current request.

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

The next planned boot withdraws this job without removing the provider or the
raw opt-in. Editing an offline root is not proof that a running daemon exited.

## Actions checks and actual device boundary

`tests/guest/ctpublish.m` compiles the actual production service into its test,
using the installed firmware's real model classes/protocols, anonymous NSXPC and
`CoreTelephonyClient`. No system service name or user subscription is used by
the test. It verifies container/context transport, canonical conversion,
heartbeat identity, ordered replacement, retired context, explicit no-service,
loss, reconnect, timeout and stale replay. Only selectors, counts and fixed
verdicts are logged. It is not a device UI test. The guest cache includes the
production module so a changed implementation forces a fresh binary.

`TestCellularNativeOptIn`/`Flags` exercise defaults, opt-in/out, existing-owner
preservation, provider/program prerequisites, raw coexistence, Wi-Fi, non-phone
identity and project-only cache rejection. Existing raw/transport regressions
remain in place. New results are recorded at the tested head, not inferred from
older #51 Xcode/guest successes.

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
