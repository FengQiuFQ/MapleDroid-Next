# Camera pixel-transfer failure boundary

Daily `91bbdf2f` has an observed camera-preview failure with the iOS controls
still visible. The bounded shared record contains repeated `cameracaptured`
breakpoints and a rejected `fragmentTransformYUV` Metal pipeline, attachment
format 546. That format is packed 10-bit two-plane RGB, not ordinary 8-bit
NV12. A rejected optional pipeline is not proof that a required draw failed.
The record does not contain the matching scaler request or IOReturn.

The preview sink in `guest/camera/preview-layer.m` calls
`VTPixelTransferSessionTransferImage` to convert NV12 into a separate BGRA
IOSurface. The provider keeps its original NV12 capture buffers. Transfer
failure leaves the original sample in the sink. Bilibili native playback is
a separate consumer; a working camera transfer does not prove video playback.

## Source boundary and unchanged policy

`kernel/iokit.cpp` retains the upstream #2386 protection: GPU-enabled
`backboardd`, unknown request extensions and detected shared-event ports
return Unsupported. CPU transfer has no verified wait/signal ABI for those
ports. Do not remove the protection or signal a guessed field.

With the existing `--log missing` option, `scaler: gate` distinguishes request
layout, backboardd policy, scalar-event index and in-band event byte offset.
`scaler: method` associates a failed selector with its IOReturn. The real
transfer reports missing surfaces, unsupported formats/layouts, invalid
source rectangles and invalid destination origins before touching pixels.
Only the new `scaler:` lines are metadata-only. They report process and
surface identifiers, formats, geometry, and error codes. With `--log missing`,
the existing IOKit logger can still dump up to 120 bytes of a request body
before the scaler gate runs, including scalar values and inline data. Keep
the full log private and share only the necessary redacted scaler fields.
Logging stays off by default. Return values, waits, signals, and transfer
pixels are unchanged.

Actions runs the real IOKit dispatch and scaler method. The transfer fixture
checks failed requests do not write pixels or leak holds, and legal NV12 and
P010 crops retain both surfaces, enter CPU-read/write dependencies and write
only the destination rectangle. Existing scaler pixel tests remain a second
control. Removing a refusal reason must fail its exact test. These are source
and ownership checks, not VTPixelTransferSession or device acceptance.

## One shared device window

The release owner controls the phone. Keep the native A path first, with
neither `bili-video.profile` nor the optional library installed. Preserve the
same resolution, formats, camera configuration and decoder choices.

For camera preview, use a designated synthetic test card without pressing the
shutter or recording. Observe five seconds of a plain card, five seconds of
its detailed side and return; record only preview-moving/black/frozen and
controls-responsive. Correlate the first failure with the bounded `scaler:`
reason, method return, process restart and pipeline refusal counts. No personal
frames or raw device log need to be shared. If the failure has no scaler
request, mark that boundary unknown rather than blaming its shared-event gate.

For native video, use the same designated synthetic clip inline, full screen
and back for ten seconds each, with audio and picture outcomes separate. Use
`guest/video/ACCEPTANCE.md` for a requested optional same-install comparison;
do not force software decode or use the adapter to hide a native failure.

This change is independently reversible and adds diagnostics only. It does
not claim to repair the current black-preview or Bilibili symptoms.
