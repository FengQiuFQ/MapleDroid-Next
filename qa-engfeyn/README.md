# Dedicated source-only QA, not an upstream resubmission

Frozen upstream base: `72d455fa2989066a81b62ea94349eeaeaab1c8dd`.
All nine full patches are independent alternatives, never an accumulated series.
Original mail patches keep their authors and DCO trailers. In particular #3105
retains bywanfeng's original contribution plus FengQiuFQ's subsequent fixes.

The selected single-variable experiment is #3047, preserving the newer sandbox
check before returning metadata-based F_OK success. Production A/B APKs differ
only in libikernel.so; every other official-baseline entry is hash-verified.
Both use the same temporary comparison certificate, not the official signer or
any existing measurement cohort. Do not replace an installed app across a signer
mismatch, uninstall it, clear data, or migrate an initialized volume for this QA.

`A-observe` and `3047-observe` are diagnostic ablations, not performance controls:
both request final metadata; only the latter takes the shortcut. They share the
same 1-in-64 per-thread numeric observer. The TLS sequence can be inherited by a
fork child. Samples are not exact per-process totals, and log/clock overhead is
not evidence of a production gain. No filenames or addresses are logged.

`regress.py` compiles/runs synthetic or firmware-free host tests only in GitHub
Actions native ARM64. The F_OK check compiles the verbatim extracted production
case with helper doubles; its negative control must catch the shortcut placed
before the sandbox check. This does not replace guest or physical-device tests.

No device is accessed by these files or this workflow. The artifacts prepare a
future separately approved, same-condition phone A/B. No speedup is claimed.
