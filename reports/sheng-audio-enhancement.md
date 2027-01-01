# Current policy after user review

The user accepted the quiet volume fix but rejected the generic effects and a
separate settings app. Xiaomi Audio is retired from the builder. The generic
DSP is bypassed by default (mode 0) and is not identified as Dolby. Keep the
volume curve, dither and gain slew while qualifying the actual stock ADSP DAP
module and its configuration. The following describes the earlier sp17
candidate, not the current selected sound-effect policy.

# sheng stereo speaker processing

The current transport is 48 kHz, 16-bit stereo. Six CS35L43 amplifiers consume
slots 0 and 1 in two groups of three. ASP RX1 is the amplifier input name;
it does not mean that both groups receive the same PCM slot. This release
keeps the amplifier routing, 18 dB hardware gain and hardware fault controls.
It does not create six independent output channels.

The portable chain processes each 480-frame period once after CoreAudio's
contexts have mixed into the shared ring, before the ADSP write. It includes
sub-bass filtering, three biquads, a complementary 220 Hz split, stereo-linked
per-band dynamics, optional frequency-limited M/S widening and a linked
-1 dBFS digital peak ceiling. It uses fixed-point arithmetic and no allocation
or floating point in the kernel processing path. The compressor gain law
approximates 2:1 in dB, with 5 ms envelope attack and 150 ms release. It applies
reduction only, without makeup gain. Volume-normalized thresholds avoid
changing the intended dynamics when the user lowers the system volume.

Xiaomi Audio exposes four immediate, persistent choices through a custom
CoreAudio CFPropertyList property: Original (bit-exact bypass after transition),
Balanced (default), Dialogue and Cinema (high-band width 1.2 with normalized
matrix gain). Changes crossfade over 10 ms; stream starts and timeline jumps
clear history. The boot test tone bypasses this processing. The settings app
runs only while open and requires no agent, root helper or polling timer.

The HAL uses the stock ODM music speaker curve's positive indices 1..150,
normalized to scalar 0..1, with a -72 dB reporting floor. Zero scalar mutes.
The last point remains 0 dB to preserve the prior HAL maximum; stock is -0.3 dB.
At scalar 0.0625 the new mapping is -59.65625 dB rather than -31.640625 dB.
These are digital gains, not acoustic measurements. A 10 ms gain slew and TPDF
16-bit conversion reduce discontinuities and low-level quantization artifacts.
The shared control ABI is version 2; matching kernel and HAL must ship together.

This is an initial portable processing chain inspired by the functional blocks
in the stock DAX profile. Its generic coefficients are not converted DAX gains.
No DAP library, Atmos object renderer, Apple AID27 DSP graph, per-driver
crossover or calibrated excursion/temperature model is included. Existing
hardware watchdog/brownout controls remain in place. Digital limiting is not
speaker protection. Positive low-bass boost waits for driver measurements.
Independent driver tuning also requires a validated multi-slot route.

Run `scripts/check-audio-enhancement-host.py` and the existing
`check-audioreach-host.py`. Tests cover curve inversion, quiet-level dither,
actual custom-property marshalling and validation, bypass, spectral response,
stereo linking, bounded peaks, history reset and transitions. Host DSP results
are not speaker response measurements. Qualification also needs the official
release, boot and same-volume listening on the tablet.

`Xiaomi Audio --capabilities` queries system decoder formats and the Apple
spatial mixer component without opening audio I/O. Component presence alone
cannot establish Atmos/JOC rendering. Apple Music Atmos remains a separate
content/player qualification and does not load Xiaomi's DAX tuning.
