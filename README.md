# Vrchat_EyeDilatation

Windows C++ app that captures the VRChat window, estimates luminance, converts it to a pupil dilation float (0..1), and sends it through OSC.

## Features
- Auto-detects a visible window containing `VRChat` in title.
- Luminance sampling from captured frame (downscaled for performance).
- Parametric curve (Sensitivity + Mid Bias) for luminance -> dilation.
- OSC UDP output (`float`) to a configurable path.
- Real-time UI with status, metrics, and output graph.

## Default settings
- IP: `127.0.0.1`
- Port: `9000`
- OSC Path: `/avatar/parameters/FT/v2/PupilDilation`
- Rate: `10 Hz`
- Sensitivity: `1.0`
- Mid Bias: `0.50`

## Controls
- **Apply**: validate/apply settings without starting.
- **Start**: start sampling + OSC sending.
- **Stop**: stop sampling.

## Performance notes
- Sampling is downscaled to reduce CPU usage.
- Recommended start point: `10 Hz`.
- If CPU impact is low, increase toward `20 Hz`.
- If needed, lower to `5 Hz` or `1-3 Hz`.

## Curve behavior
- Output is dilation: `0 = small pupil`, `1 = large pupil`.
- Bright scenes tend toward lower output.
- Dark scenes tend toward higher output.
- Tune with:
  - **Sensitivity**: steepness of reaction.
  - **Mid Bias**: luminance pivot point (0..1).

## Build
Open `Vrchat_EyeDilatation.vcxproj` in Visual Studio and build (x64 recommended).
