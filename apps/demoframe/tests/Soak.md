# Synthetic recording soak

Run from the folder containing the Release executable. Use a separate results directory for each run. DemoFrame replaces a prior DemoFrame soak report of the same name.

```powershell
Start-Process .\DemoFrameTests.exe -ArgumentList '--soak', 'qa-short', '10' -WindowStyle Hidden -Wait -PassThru
Get-Content .\qa-short\soak.txt

Start-Process .\DemoFrameTests.exe -ArgumentList '--soak', 'qa-long', '1800' -WindowStyle Hidden -Wait -PassThru
Get-Content .\qa-long\soak.txt
```

The duration accepts 1 to 1,800 whole seconds. The short run schedules 600 frames. The long run schedules 108,000 frames, with additional time for decoding and verification. At the 32 Mbps target, allow about 7.2 GB for the long draft plus free space for finalization on the local app data drive. Keep the PC awake. After success or a handled failure the test discards its own draft and leaves the English report in the results directory.

## What the report measures

- The test generates a moving 1920 × 1080 D3D11 image at 60 scheduled frames per second. Each frame contains a binary ID, a complementary row, and matching bright color patches. One patch goes under a solid privacy mask before the normal recording writer receives the frame.
- Recording samples include process CPU as a percentage of total machine capacity, private committed memory in MiB, maximum cumulative start lag and a cumulative count of starts delayed by at least one frame. Samples exclude finalization and decoding. GPU memory is outside the private memory measurement.
- Late frames can catch up. If start lag exceeds 1.5 seconds the test stops submitting frames and fails. Unsubmitted frames are reported separately from missing IDs in the encoded movie. Missing hardware confirmation can mean software encoding or an encoder that did not expose its device identity.
- Every decoded frame is checked for its expected ID and ordering, a dark mask interior and a bright unmasked control with the correct alternating color. The test also checks dimensions, the duration when available within one frame, and draft cleanup.

Exit code 0 means all frames and checks passed. Review the resource and timing samples separately for performance regressions. Code 1 means a run or check failed. Code 2 means invalid arguments or an unavailable report location.

**The synthetic test never captures a window or display.** It cannot measure fresh Windows.Graphics.Capture input frames per second, desktop capture loss, mouse synchronization or the responsiveness of the recording controls.

## Live Windows.Graphics.Capture pacing

Run this separate test from the Release folder on an interactive Windows 11 desktop. It needs a monitor that refreshes at 60 Hz or more and a new results directory. The source is a generated 1920 × 1080 window with an eight-pixel corner on the fastest available display. The test does not capture a monitor or any other window.

```powershell
Start-Process .\DemoFrameTests.exe -ArgumentList '--live', 'qa-live', '600' -WindowStyle Hidden -Wait -PassThru
Get-Content .\qa-live\live.txt
```

The source presents a new numbered surface every 1/60 second. Capture uses the same WGC frame pool, QPC clock, mask shaders and recorder as the application. The test checks each decoded frame ID against the original sequence. Its loss rate is the share of source IDs missing from the output. Repeated copies of a previous frame do not contribute to the unique count.

The test passes when there are no invalid IDs, reversed IDs or mask failures, the output has the expected number of frames and fewer than 1% of the source IDs are missing. This includes compositor timing and source scheduling. It does not measure real mouse latency or simultaneous multi-display recording. A 600-second run needs about 2.4 GB for the temporary recording plus time to decode the result.
