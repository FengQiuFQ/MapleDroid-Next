# Camera2 capture on the D27 guest

Build the arm64e guest provider with `scripts/build-camera.sh` before
`scripts/build-apk.sh`. The APK carries the provider. Before booting a new or
existing firmware root, the app enumerates front and rear Camera2 YUV outputs.
fwprep configures the D27 capture profile from that root, installs the provider
and publishes its IOKit services. The app keeps the profile found on first setup alongside the
configured file so later upgrades can regenerate either lens. It selects JPEG
when the guest user has not previously chosen an encoding. A first camera request prompts for
Android camera access.

The bridge sends NV12 preview and still buffers over a local socket. If Camera2
rejects the paired streams, it uses preview frames for still capture. The guest
preview sink converts NV12 without changing other compositor layers.

The provider delivers each preview frame to all enabled NV12 video outputs with
a handler and pool, including outputs configured after capture starts. Each
output keeps its own pool and resolution; still images use only shutter frames.
The VGA session preset keeps a 640×480 device format where the physical stream
can supply it, sharing that stream with the other formats.

Camera outputs QA runs the actual pump and CoreVideo pools in Actions, with
sanitizers, configuration changes, restart and callback-driven stop. It also
cross-compiles the arm64e provider. These checks establish frame delivery and
lifetime behavior, not device capture latency. Coordinated device acceptance
still checks preview → recording → preview, front/rear lenses, Photos playback
and enabled video-data callbacks at the requested format.

On a foreground device, close the guest Camera and run
`python3 spikes/camera/test-stream.py --package dev.idroid.panel` to exercise
the two Android streams and reopen the first available lens.

During a live output replacement, the provider retains the previous complete
handler/pool pair until both `VideoOutputHandlers` and
`VideoOutputConfigurations` have been supplied, in either order. Enable/disable
changes apply independently. The initial retained pair is published under the
stream lock before the pump is queued, so a partial update in that interval is
not mistaken for a complete replacement. Restarting takes the latest configured
pair.

StillImage keeps its startup handler and pool for the whole session, as before;
live still-recipient replacement requires a restart. While only one half of a
replacement has arrived, the previous complete pair remains active. Once the
complete handler/pool pair differs from the active StillImage pair, a new
StillImageCaptureNow returns -12780 without sending a shutter command. Frames
already accepted by the old session still use its original handler and pool;
stop/start activates the new pair. The current bridge has no shutter request IDs
or failure replies, so it does not infer a recipient FIFO from uncorrelated
tagged frames. A missing shutter response therefore creates no stale recipient
for a later capture. Disabling StillImage prevents a new shutter immediately
without losing a previously accepted frame. Every consumer of one incoming
frame receives one shared PTS, including an initial zero camera timestamp.
