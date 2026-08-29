# Vrchat_EyeDilatation

Vrchat_EyeDilatation is a Windows C++ application that captures the visible VRChat window, estimates scene luminance, converts it through an editable luminance-to-dilation curve, and sends pupil dilation over OSC. It keeps the continuous `0.0` to `1.0` Float output for local use and can also send a synchronized 3-bit, 8-level representation through three Bool parameters for remote avatar visibility.

## Features

- Automatic detection of the visible `VRChat.exe` window
- Downsampled luminance capture to limit CPU usage
- Configurable luminance-to-dilation curve editor with up to 64 points
- Logarithmic luminance graph and real-time history
- Continuous Float OSC pupil-dilation output
- Three configurable Bool OSC outputs encoding 8 dilation levels
- Optional binary hysteresis to reduce threshold chatter
- Optional auto-start when VRChat is detected
- Current luminance, dilation, remote level, binary value, and individual bit states in the UI
- Automatic INI persistence for general, curve, binary-output, and auto-start settings

## Default settings

| Setting | Default value |
|---|---|
| IP address | `127.0.0.1` |
| Port | `9000` |
| Sampling rate | `10 Hz` |
| Continuous OSC path | `/avatar/parameters/FT/v2/PupilDilation` |
| Binary output | Enabled |
| Binary hysteresis | Enabled, `10%` of one level step |
| Auto-start when VRChat is detected | Disabled |

Defaults are used only when the INI file or corresponding setting is missing. Existing saved settings and custom curves are preserved.

## Luminance curve

The editable curve is the authoritative conversion from measured luminance to continuous dilation:

| Luminance | Dilation |
|-----------|----------|
| 0.001000000 | 1.000000000 |
| 0.057126090 | 0.498701304 |
| 0.205905989 | 0.244155839 |
| 0.429628760 | 0.000000000 |

These default values are the values that worked best for the author during testing. They are provided as a useful starting point and can be changed directly from the curve editor. They are not universal or physiologically calibrated.

Values outside the curve are clamped to its first or last point. Values between adjacent points use linear interpolation. The graph uses a logarithmic horizontal axis so dark-scene luminance values remain easy to distinguish.

### Curve controls

- Left-click a point to select it.
- Drag a point to change its luminance and dilation.
- Double-click inside the graph to add a point.
- Right-click a point to delete it.
- Use the numeric point fields and **Apply point** for exact values.
- **Add point** adds an automatically positioned point.
- **Delete point** removes the selected point.
- **Reset curve** restores the default four-point curve shown above.

Valid luminance values are `0.001` to `1.0`; valid dilation values are `0.0` to `1.0`. The curve must contain at least two points.

## OSC output

The final dilation produced by the curve drives both output forms.

### Continuous Float output

The default local parameter is:

```text
/avatar/parameters/FT/v2/PupilDilation
```

It receives the continuous Float value from `0.0` to `1.0`.

### Binary Bool output

The default remote parameters are:

```text
/avatar/parameters/FT/v2/PupilDilation1
/avatar/parameters/FT/v2/PupilDilation2
/avatar/parameters/FT/v2/PupilDilation4
```

They are actual OSC Bool values with weights 1, 2, and 4. The application rounds the continuous value to the nearest of eight evenly spaced states:

| Level | Bits (4-2-1) |
|---:|:---:|
| 0 | `000` |
| 1 | `001` |
| 2 | `010` |
| 3 | `011` |
| 4 | `100` |
| 5 | `101` |
| 6 | `110` |
| 7 | `111` |

All three binary paths are editable in the application. Binary output can be disabled without stopping the continuous Float output. Bool states are normally transmitted only when the binary level changes, with complete state sends when required by startup or configuration changes.

### Binary hysteresis

Optional hysteresis prevents rapid toggling between adjacent levels when dilation is close to a decision threshold. It is enabled by default at `10%` of one level step and can be configured from `0%` to `45%`.

## Auto-start

Enable **Auto-start when VRChat is detected** to let the application wait while VRChat is absent and automatically begin capture and OSC transmission when VRChat appears. This option is disabled by default; the existing **Start** and **Stop** controls remain available.

After a manual Stop, the application stays stopped while that same VRChat session remains detected. Once VRChat disappears, the latch resets, and a later VRChat session may auto-start again. Pressing Start manually also clears the latch.

## How capture works

1. The application locates the visible VRChat window.
2. It downsamples the displayed image to a maximum sample width of 256 pixels.
3. RGB values are converted to approximate linear-light values.
4. Average scene luminance is calculated.
5. The editable curve converts luminance to a continuous dilation value.
6. The Float value is sent through OSC.
7. If enabled, the same value is quantized and sent through the three binary Bool parameters.

VRChat must be visible and not minimized. Capture uses pixels displayed on screen, so covering windows or overlays can affect the result.

## Configuration file

Settings are stored next to the executable in `eye_dilation_settings.ini`.

```ini
[Settings]
Ip=127.0.0.1
OscPath=/avatar/parameters/FT/v2/PupilDilation
Port=9000
SampleRateHz=10
AutoStartOnVrchatDetected=0

[Curve]
Count=4
Point0=0.001000000,1.000000000
Point1=0.057126090,0.498701304
Point2=0.205905989,0.244155839
Point3=0.429628760,0.000000000

[BinaryOutput]
Enabled=1
Path1=/avatar/parameters/FT/v2/PupilDilation1
Path2=/avatar/parameters/FT/v2/PupilDilation2
Path4=/avatar/parameters/FT/v2/PupilDilation4
HysteresisEnabled=1
HysteresisPercent=10.000
```

Older INI files remain compatible. Missing settings receive their defaults, while a valid saved curve with at least two points remains unchanged. Legacy conversion settings are not used by the editable curve.

## Build and distribution

Requirements:

- Windows 10 or Windows 11
- Visual Studio with the **Desktop development with C++** workload
- Windows SDK

Open `Vrchat_EyeDilatation.vcxproj`, select the `x64` platform, and build. The project currently uses C++20 and links WinSock through `ws2_32.lib`.

Use **Release x64** for distributed builds. The project does not explicitly override Visual Studio's runtime-library setting, so the selected Visual Studio configuration supplies its normal runtime default.

The sampling-rate range is `1` to `120 Hz`; `10 Hz` is the default and recommended starting point.
