# Vrchat_EyeDilatation

A Windows C++ application that captures the visible VRChat window, estimates the average scene luminance, converts it into a pupil dilation value, and sends the result through OSC as a float between `0.0` and `1.0`.

## Features

- Automatically detects the visible `VRChat.exe` window.
- Captures and downsamples the VRChat image to reduce CPU usage.
- Computes average luminance from the captured frame.
- Sends pupil dilation through OSC over UDP.
- Fully configurable luminance-to-dilation curve.
- Logarithmic luminance axis from `0.001` to `1.0`.
- Real-time marker showing the current luminance and dilation.
- Real-time history graph of the values sent through OSC.
- Automatic settings and curve persistence in `eye_dilation_settings.ini`.
- Supports up to 64 curve points.

## Default OSC settings

| Setting | Default value |
|---|---|
| IP address | `127.0.0.1` |
| Port | `9000` |
| OSC path | `/avatar/parameters/FT/v2/PupilDilation` |
| Sampling rate | `10 Hz` |

## Default curve

The output represents pupil dilation:

- `0.0` = smallest pupil
- `1.0` = largest pupil

| Luminance | Dilation |
|---:|---:|
| `0.001` | `1.00` |
| `0.010` | `0.25` |
| `0.100` | `0.50` |
| `0.200` | `0.75` |
| `0.300` | `0.00` |

Values outside the configured curve are clamped to the first or last point. Values between two points are calculated using linear interpolation.

The graph uses a logarithmic horizontal axis so low luminance values such as `0.001`, `0.01`, and `0.1` remain easy to distinguish.

## Main controls

- **Apply**: validates and saves the OSC configuration without starting capture.
- **Start**: starts luminance capture and OSC transmission.
- **Stop**: stops capture and OSC transmission.

## Curve editor

The curve can be modified directly from the graphical interface.

### Mouse controls

- **Left-click a point**: select it.
- **Drag a point**: change its luminance and dilation.
- **Double-click inside the graph**: add a point at the clicked position.
- **Right-click a point**: delete it.

### Point editor controls

- Select a point from the **Curve points** list.
- Enter an exact luminance value.
- Enter an exact dilation value.
- Click **Apply point** to save the new values.
- Click **Add point** to add a point automatically.
- Click **Delete point** to remove the selected point.
- Click **Reset curve** to restore the default curve.

The curve must contain at least two points.

Valid ranges:

- Luminance: `0.001` to `1.0`
- Dilation: `0.0` to `1.0`
- Maximum number of points: `64`

## How it works

1. The application locates the visible VRChat window.
2. The window image is downscaled to a maximum sample width of 256 pixels.
3. RGB values are converted to approximate linear-light values.
4. The program calculates average luminance.
5. The editable curve converts luminance into a dilation value.
6. The resulting float is sent to the configured OSC address.
7. The current value is displayed on the curve and added to the history graph.

## Configuration file

Settings are stored automatically next to the executable in:

```text
eye_dilation_settings.ini
```

Example:

```ini
[Settings]
Ip=127.0.0.1
OscPath=/avatar/parameters/FT/v2/PupilDilation
Port=9000
SampleRateHz=10

[Curve]
Count=5
Point0=0.001000000,1.000000000
Point1=0.010000000,0.250000000
Point2=0.100000000,0.500000000
Point3=0.200000000,0.750000000
Point4=0.300000000,0.000000000
```

The file is loaded when the application starts and updated whenever the configuration or curve changes.

## Build

### Requirements

- Windows 10 or Windows 11
- Visual Studio with the **Desktop development with C++** workload
- Windows SDK
- C++17 or newer

### Steps

1. Open `Vrchat_EyeDilatation.vcxproj` in Visual Studio.
2. Select the `x64` configuration.
3. Ensure the C++ language standard is set to C++17 or newer.
4. Build and run the project.

The application uses the Windows API and WinSock. `ws2_32.lib` is linked directly from the source code.

## Performance notes

- The capture is downscaled before luminance calculation.
- `10 Hz` is the recommended starting rate.
- Increase the rate if you want a faster response and CPU usage remains acceptable.
- Reduce it to `5 Hz` or lower if necessary.
- The allowed sampling-rate range is `1` to `120 Hz`.

## Important limitations

- The VRChat window must be visible and must not be minimized.
- Capture is based on the pixels currently displayed on screen.
- Other windows or overlays covering VRChat may affect the measured luminance.
- The application currently targets Windows only.
