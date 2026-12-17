# Preview producer completion and reuse checks

The Daily `91bbdf2f` report is a black camera preview while the UI remains
visible. The existing capture records a refused `fragmentTransformYUV` pipeline
(color attachment format 546) and repeated `cameracaptured` breakpoints. It does
not identify one gesture's producer queue, command buffer, event, surface and
display transaction. These Host regressions do not establish the cause of that
report or add support for the refused format.

## Boundaries under test

The source-only GPU Host workflow compiles the actual production methods and
the pinned wire types on Actions, under ASan/UBSan. No device, local build,
firmware modification or alternate APK is needed.

- `test_present_completion.py` extracts the service loop's control-ring drain
  and `flush_control` lambda, in addition to `post_present`/`present_answered`.
  Interleaved pipeline-refusal reflections, ordinary failed completions and
  successful block-release completions retain their exact owner and bytes.
  `IDCP` alone marks a window copy drawn; a present's refusal remains distinct.
  Replies after a caller detaches cannot finish a newer present of a reused
  surface. A negative control that discards all ordinary completions must fail.
- `test_display_signal_batch.py` uses the actual event drain/import/wait/signal
  methods and `gpulink::run_swap`. Seventy unrelated compositor signals cross
  the 64-entry batch boundary without satisfying the preview producer's wait.
  Only a successful copied result posts the matching release. A held image,
  rejected present or disconnected wait posts no release. An old signal already
  snapshotted before unname cannot advance a replacement port with the same name.
- `test_surface_offsets.py` rotates three preview slot IDs through 24 frames.
  Camera and consumer holds share the accepted grant; refused/aborted release
  retains its index and generation for reacquisition. Retirement preserves dirty
  pixels and another queue's write. Late retirement cannot reach an erased block
  or a replacement with the same surface ID and allocation offset.

The device and socket replies are controlled fixtures. In particular,
`display_signal` currently posts a fixed-size set-value command without waiting
for a device reply. Observing that post or its host-side value is **not** proof
that the device accepted the signal. Injecting a post error does not establish
that production can take that failure path. Checked device signaling remains a
separate interface investigation; these checks neither add a fake acknowledgement
nor delete a dependency.

## Coordinated acceptance

Do not change resolution, renderer, camera permissions or user data for this
test-only increment. In the next mainline device window, retain the ordinary
camera/Bili controls and collect one preview attempt with the existing Host
trace/surface-flow diagnostics if needed. Preserve each process/session's full
queue and object IDs. Associate producer publish, scheduled/complete, surface
grant serial, wait event/value, copied transaction, release and subsequent reuse
before attributing a missing picture to the Host. A pipeline that was rejected
before a command buffer was published has no demonstrated completion to lose.

Keep the complete attempt and sustained-motion window separate, including
capture gaps and the visible UI control. This regression adds no production
change or measured frame-rate improvement; it needs no component rebuild for
deployment. Its focused commit can be reverted independently of #254/#267/#271.
