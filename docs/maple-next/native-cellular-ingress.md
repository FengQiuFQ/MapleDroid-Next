# Native cellular read ingress (#9 / #51)

This opt-in is a production **raw CommCenter request receiver**, not another CT
observer. It is not a registered CoreTelephony SIM or a native UI acceptance
claim. Default phone behavior is unchanged. Keep #51 draft.

## Data path and scope

`PacketRegistration` checks Android's actual active data subscription. Its dated
PS/WWAN record follows IDPS -> `sensors::active_line` -> the entitled
`net.idroid.cellular` sysctl -> on-demand `dev.idroid.cellular` -> authenticated
`subscribe.c` -> `ct_status.c` -> `com.apple.commcenter.xpc` raw requests.

Wire names and the read-only request shape come from Barnabe Jouanard's public
[upstream #2419, pinned 30eb288d](https://github.com/tiann/iDroid/blob/30eb288dc0e6ed37a53bb2e6f03335dc32b68613/guest/telephony/ct_status_xpc.m).
This implementation is independent: no source providing synthetic identities,
fixed SIM contexts, default operators or successful no-op writes is imported.

The supported requests are `kGetDataStatus` and `kRegistrationGetProperty`. With a current registered
observation and known LTE/NR, it returns only
`kCTRegistrationRadioAccessTechnology` (`LTE`/`5G`), or `kRegistrationRAT`
for the registration request, and `kError=0`. A dated
explicit PS-unregistered observation returns `NONE`; that is not a claim about
voice, emergency service or signal level. A withdrawn, expired, unknown or lost
source returns `kError=ENODATA` **without** a RAT. Unknown and mutating requests
return `ENOTSUP`; a missing request name returns `EINVAL`.

Data attached/active/enabled, SIM ready/present, carrier, signal bars, country,
roaming, slot, UUID, ICCID, IMEI, phone number and account are absent. None can
be derived from the current source. LTE includes the unknown NSA case, not a
5G/5G+ display override. No SystemStatus setter or UI drawing is used.

Every reply rechecks source and lease lifetime under the same lock as revoke.
A reply already sent before withdrawal can still be in transit; there is no
claim of a system-side revocation receipt. Subsequent requests cannot renew or
read an expired sample. `subscribe.c` still rejects old-session deliveries and
clears state on interruption, explicit withdrawal and timeout.

## Reversible activation, release-owner window only

Before a planned boot of a matching prepared phone root:

```sh
fwprep job -root ROOT -ct-status
```

This records a separate opt-in and adds the on-demand
`dev.idroid.cellular.status` job running
`/usr/libexec/idroid-cellular --native-ps-status`. The ordinary provider stays
separate. The job owns only `com.apple.commcenter.xpc`, and only while no other
job declares that service. Existing native jobs, Wi-Fi and
`com.apple.commcenter.coretelephony.xpc` are untouched. It does not re-enable
CommCenter, baseband, accounts or any radio permission.

```sh
fwprep job -root ROOT -no-ct-status
```

The next planned boot removes the experimental job while retaining the
ordinary provider and other services. A flag/cache edit is not proof that an
already running process ended. Do not change a live user system for this test.
Removing the opt-in is the behavior rollback; reverting the dedicated source
commit is the code rollback.

## Offline checks

GitHub Actions only; no local full build or phone access:

- `TestCellularStatusOptIn`: default unchanged, opt-in and opt-out, idempotence,
  missing program, non-phone identity, existing service owner preservation,
  Wi-Fi preservation and own-jobs-only cache negative control.
- `tests/guest/ctstatus.c`: includes the actual production connection receiver
  and source callback, through real anonymous libxpc; registered LTE/NR,
  explicit no service, unknown RAT, withdraw,
  deadline, transport loss, stale pre-reconnect message, recovery and failed
  mutations. No copied test-server implementation or fake XPC API is used.
  Fixtures are test-only, not a runtime input path. It runs on macOS
  and as an arm64e guest under ikernel. This is transport/handler validation,
  not a real system UI test.
- `tests/guest/ctnative.m`: queries the actual loaded CoreTelephony service
  protocol and selected native client/context selectors on the guest runtime.
  It checks the selected descriptor/context/notification/data block-reply signatures without
  registering a system service, creating a SIM context or contacting a radio. A missing
  protocol or incompatible signature fails on iOS; macOS absence is reported
  separately. The anonymous redirection below exercises a real framework
  consumer; it is not a production service or system UI delivery test.
- APK's existing Xcode job compiles and signs the production multi-source
  binary; verify its archive against the submitted head. No independent QA
  APK or device installation is requested here.

## First remaining gap and device acceptance

The raw request receiver is not the NSXPC
`com.apple.commcenter.coretelephony.xpc` subscription owner. In the reference,
`getCurrentDataSubscriptionContext` and `getActiveContexts` create fixed
UUID/slot/account contexts. Next has no truthful native context mapping for
the host's generation-only line, so those objects are not constructed here.
There is also no native change-notification/revocation acknowledgement path.

### Selected native requests and the source boundary

| Input / selector | Current reply | Invalidation |
| --- | --- | --- |
| raw `kGetDataStatus` | `kCTRegistrationRadioAccessTechnology` only, from the dated live PS observation | Every request rechecks the lease; loss/withdrawal omits RAT with `ENODATA` |
| raw `kRegistrationGetProperty` | `kRegistrationRAT` only, from the same observation; no voice/display registration, provider or signal fields | Same-RAT line replacement explicitly withdraws before the new generation |
| NSXPC `getDescriptorsForDomain:completion:` | The actual framework's first request; the anonymous regression returns `ENODATA` because no service instance mapping is established | Its domain argument is `NSInteger` (`q` on the tested arm64e runtime), not an object |
| NSXPC `getCurrentDataSubscriptionContext:` | No production mapping exists from the source to a native subscription context | Do not create a UUID/account or select a fixed slot to satisfy this selector |
| NSXPC `getActiveContexts:` | No production native context set is established | An empty successful set would incorrectly turn unknown mapping into known absence |
| NSXPC `registerForNotifications:completion:` | Native registration and callback lifecycle are still unimplemented | Do not acknowledge notification registration that has no delivery/revoke path |
| Native client `getInternetDataStatus:` | An asynchronous completion, not a synchronous object / `NSError **` getter; the tested encoding is `v24@0:8@?16` | A callback alone does not establish that the native service received a request |

The standalone `ctnative` regression redirects the real
`CTTelephonyNetworkInfo` consumer's NSXPC connection to an **anonymous test-only**
listener. That listener returns an explicit mapping error, not a synthetic
subscription. It checks whether the actual native consumer reaches the descriptor
request and handles unavailable mapping without acquiring a fabricated active
line. The redirect is restored in `finally`, is confined to the test process,
and is not compiled into the production daemon. It registers no system name
and logs only selectors/counters, never arguments or identifiers. This is an
executable negative control for the system-consumer boundary, not evidence that
any of the three system surfaces works.

On `10807727`, [Test 49989664636](https://github.com/FengQiuFQ/MapleDroid-Next/actions/runs/49989664636)
passed Xcode guest compilation and the installed-firmware arm64e run. The real
`CTTelephonyNetworkInfo` produced one redirected connection, two descriptor
requests, zero context requests and one notification registration request.
After explicit `ENODATA`/`ENOTSUP` replies it exposed no active service key or
RAT entry. Thus this run stops **before** a subscription-context read; it does
not demonstrate successful context consumption. The runtime also lacks the
proposed `defaultServiceDescriptor` factory. Presence of
`telephonyDescriptorWithInstance:` alone supplies no real instance value.
Each test handler's argument types are compared with the loaded protocol before
NSXPC dispatch, including the scalar domain argument.

The earlier declaration of `getInternetDataStatus:` as a synchronous getter
failed that ABI check on `feba9809`; `8b748161` corrects it to the actual
asynchronous completion. `ctnative info`, `ctnative data` and `ctnative radio`
run in separate processes to rule out interference from a process-wide
connection cache after the intentionally failed descriptor control.

On `e3dc2da3`, [Test 49996810228](https://github.com/FengQiuFQ/MapleDroid-Next/actions/runs/49996810228)
passed Xcode guest-build, kernel/host compilation and ARM64 local tests. Its
installed-firmware test **failed** the old assumption that this unscoped data
query must reach the service. The independent `data` process made one redirected
connection, then returned no status and `NSPOSIXErrorDomain/ENODEV` (19), with
zero descriptor, context, data and envelope requests. The `info` process still
reached two descriptor requests and one notification registration. Isolation
therefore did not resolve this boundary. These results do not establish why
the native client considers the device unavailable, or that any production
endpoint received this data query.

The regression now distinguishes this exact local no-device rejection from
an actual service `ENODATA` response. An arbitrary callback, connection error,
missing redirection or another error code still fails. Both recognized
outcomes explicitly report `native_read=unproven`; neither is publication or
UI acceptance. The separate `info` check continues to require actual native
descriptor delivery. This is an executable compatibility counterexample,
not a newly implemented production backend.

The `copyRadioAccessTechnology:completion:` service selector used by the
older public reference is absent from this installed firmware's
`CTXPCServiceInterface` (run `49995628842`). The regression reports that
compatibility boundary explicitly; it does not register a replacement selector
or treat its absence as a successful read. Required descriptor/context/data
ABI assertions still fail on a mismatch. Only current runtime declarations
can establish the next production receiver's selector and reply shape.
The same run verifies the native return container's
`initWithDescriptors:` (`@24@0:8@16`) and `descriptors` (`@16@0:8`) declarations.
Its presence does not supply the missing real descriptor instance.

The regular-app source already supplies its PS/WWAN fields. Root read access
does not resolve the native context ABI or create a legitimate notification
owner. No Root path, additional permission or radio control is added here.

### Shared candidate prerequisites

The formal Next tree checked at `a38afd4d` contains `PacketRegistration.java`
but none of `kernel/cellular.h`, `guest/cellular/` or
`scripts/build-cellular.sh`. A unified APK from that tree does not include
this draft's provider or raw receiver. Recheck the final candidate tree and
component archive inputs before reserving a device observation window.

The smallest next production change is a native descriptor/context receiver
backed by an evidenced mapping for the same active host line, followed by
native notification and withdrawal handling. It needs the runtime's actual
descriptor return model and a genuine service-instance mapping. The current
generation-only observation supplies neither a SIM context nor a slot; a
constant slot, generation-as-instance or random UUID is not a substitute.
Keep the receiver independently reversible and preserve existing service
owners. Merely registering the native service name is not this change.

Before device access, the existing Actions installed-firmware runner can run
`IDROID_TARGET=local IDROID_PREPARE=skip scripts/test-guest.sh --no-host ctstatus ctnative`.
Those anonymous tests do not join SpringBoard's running service graph. For
the one shared package, record its source SHA and checksum, source inclusion,
ordinary mode, actual native owner/binding/revocation receipts and each
surface separately. Observe only natural registration, loss, recovery and
independently confirmed same-RAT replacement. Missing events, Wi-Fi-obscured
indicators and missing receipts stay unproven. No radio or permission changes,
account access, identifiers or raw UI captures are needed.

In the shared release window, first establish whether the actual native
consumer requests `kGetDataStatus` and accepts omitted unknown fields/nonzero
errors. Record only request-name counters and enum results, never request
contents or identifiers. Then observe native status bar, Control Center and
Settings separately on existing natural registration/loss/recovery events.
Do not toggle the radio, collect identifiers, treat DNS/HTTPS as proof or mark
an absent subscription context as passed. Failure to progress beyond a CT
context request is the next concrete boundary, not permission to invent one.
