# RpiCamera::RpiCameraManager

## 1. Purpose and scope

`RpiCameraManager` captures still images from a Raspberry Pi camera (CSI
camera modules such as the Camera Module 3 / IMX708) on Linux. Each
`TAKE_IMAGE` command captures one frame and writes it to a file as a JPEG.

The camera is driven through the libcamera library and the frame is encoded
with libjpeg, both called in-process. The component runs no command-line
tool (`rpicam-still`, `libcamera-still`) and does not use OpenCV.

Out of scope: video, raw (DNG) capture, autofocus control, more than one
camera (the first camera libcamera lists is used), and downlink of the file
(use a file downlink service such as `Svc.FileDownlink` or CFDP).

| File | Responsibility |
| --- | --- |
| `RpiCameraManager.fpp` | Command, parameters, events, telemetry, ports |
| `RpiCameraManager.cpp` | Capture sequence, parameter checks, image file, F Prime handlers |
| `Camera.hpp` | `Camera` and `ImageSink` interfaces between the component and the camera library |
| `LibcameraCamera.cpp` | `Camera` on libcamera and libjpeg (the only file that includes them) |
| `NoCamera.cpp` | `Camera` of a build without libcamera: lists no camera |

## 2. Requirements

| ID | Requirement | Rationale | Verification |
| --- | --- | --- | --- |
| RPICAM-001 | On `TAKE_IMAGE` the component shall capture one frame from the camera and write it as a baseline JPEG to the file the command names, replacing an existing file. | The purpose of the component. | Unit test, hardware test |
| RPICAM-002 | The component shall use the camera through a library interface in its own process; it shall start no other program and shall not use OpenCV. | Starting programs is unbounded in time and memory and hides errors; OpenCV is a large dependency. | Inspection, hardware test |
| RPICAM-003 | Image width, image height, JPEG quality, exposure time, analog gain, brightness, contrast, saturation, sharpness, the number of settle frames and the frame timeout shall be parameters, read at the start of every capture. | Camera properties are set in operation, without a new build or a restart. | Unit test, hardware test |
| RPICAM-004 | A capture shall fail with reason `INVALID_SETTING`, without using the camera or creating a file, when a parameter is outside the range of section 4; an `InvalidSetting` event shall name each such parameter. | A value from the ground is not trusted; the operator learns which value to correct. | Unit test |
| RPICAM-005 | A capture shall fail with reason `NO_CAMERA` when the camera library lists no camera. | A detached camera is the most likely fault and is told apart from other faults. | Unit test, hardware test |
| RPICAM-006 | A capture shall fail with reason `CAMERA_ERROR`, the step and the library return code when a camera or JPEG library call fails or the frame is in error or incomplete. | The step and code locate the fault. | Unit test |
| RPICAM-007 | A capture shall fail with reason `TIMEOUT` when the kept frame has not arrived within `FRAME_TIMEOUT` milliseconds of the start of the stream. | A camera that delivers no frame must not hold the component. | Unit test |
| RPICAM-008 | A capture shall fail with reason `FILE_ERROR`, the step and the `Os::File` status when the image file cannot be opened or written. | Storage faults (bad path, no permission, no space) are told apart from camera faults. | Unit test, hardware test |
| RPICAM-009 | A failed capture shall leave no image file from that capture. | A partial JPEG must not be taken for an image. | Unit test, hardware test |
| RPICAM-010 | While a capture is in progress a further `TAKE_IMAGE` shall be refused with reason `BUSY` and an `EXECUTION_ERROR` response, without disturbing the capture in progress. | There is one camera; queuing captures would use stale parameters and an unbounded queue. | Unit test |
| RPICAM-011 | Every `TAKE_IMAGE` shall receive exactly one command response: `OK` after the file is written, else `EXECUTION_ERROR`. | Sequences wait on the response. | Unit test |
| RPICAM-012 | The camera shall be stopped and released at the end of every capture that used it, on success and on failure, and the next capture shall not depend on the result of the last. | The camera is free for other users between captures, and a fault does not persist. | Unit test, hardware test |
| RPICAM-013 | The component shall emit `CaptureStarted` when a capture is accepted, `ImageCaptured` (file, width, height, size) on success and `CaptureFailed` (reason, step, code) on failure. | Operators see the result of every command. | Unit test |
| RPICAM-014 | The component shall report the number of images captured, the number of failed commands and the size of the last image as telemetry, each at start and on change. | Trending without events. | Unit test |
| RPICAM-015 | The component shall answer health pings between captures. | A stuck capture is detected by `Svc.Health`. | Unit test |
| RPICAM-016 | Memory used for the image shall be bounded and independent of the JPEG size: the JPEG is written to the file in chunks of 64 KiB. | No worst-case JPEG buffer is needed for large images (a 4608 x 2592 image is several megabytes). | Inspection, hardware test |
| RPICAM-017 | A build without the camera libraries shall be possible; its captures fail with `NO_CAMERA`. | Development hosts and CI have no libcamera. | Unit test (built this way) |

## 3. Design

### 3.1 Component

`RpiCameraManager` is an active component. A capture takes seconds
(exposure and white balance settle over `SETTLE_FRAMES` frames), so it runs
on the component's own thread.

```mermaid
sequenceDiagram
    participant G as Ground
    participant C as RpiCameraManager (caller thread)
    participant T as RpiCameraManager (own thread)
    participant L as Camera (libcamera, libjpeg)
    participant F as Os::File
    G->>C: TAKE_IMAGE(fileName)
    Note over C: guarded: busy? refuse : set busy
    C-->>G: CaptureStarted
    C->>T: capture (internal port)
    T->>T: read and check parameters
    T->>L: detect, open, configure, start, waitFrame
    T->>F: open
    T->>L: encode
    L->>F: write (64 KiB chunks)
    T->>F: flush, close
    T->>L: stop, close
    T-->>G: ImageCaptured / CaptureFailed, telemetry, command response
```

- `TAKE_IMAGE` is a guarded command. Its handler, on the dispatcher's
  thread, tests and sets the busy flag under the component guard, emits
  `CaptureStarted` and sends the internal port `capture` to the component
  thread. A command that finds the flag set is refused there (`BUSY`), so
  at most one `capture` message is ever queued. A command that finds the
  queue without room (pings waiting behind a capture) is refused the same
  way. `Svc.Health` keeps at most one ping outstanding, so a queue size of
  2 or more always has room.
- The busy flag and the two counters are written under the guard; the
  capture itself runs without it.
- The steps run in the order of the `FailStep` enumeration. The first
  failing step ends the capture; `stop` and `close` are then still called
  on the camera, and an image file already created is removed.
- The image file is opened only after the frame is in hand, so camera
  failures create no file.
- The camera is open only during a capture.

### 3.2 Camera interface

`Camera` (`Camera.hpp`) separates the component from the camera library.
The topology hands the component one `Camera` with
`configure(RpiCamera::getCamera())` before the component starts.
`getCamera()` returns the libcamera implementation, or `NoCamera` in a
build without libcamera. Unit tests hand in a scripted substitute.

`LibcameraCamera`:

- asks for one YUV420 stream of the requested size.
  A size the camera pipeline adjusts is refused (`CAMERA_ERROR` at
  `CONFIGURE`, `-EINVAL`): the image is never silently another size;
- sets exposure time, analog gain, brightness, contrast, saturation and
  sharpness as libcamera controls when the stream starts. A fixed exposure
  time or gain also sets the exposure or gain mode to manual (libcamera 0.5
  and later ignore the value otherwise). A value that
  means "unchanged" (see section 4) is not sent. A control the camera does
  not have is refused (`CAMERA_ERROR` at `START`, `-ENOTSUP`);
- discards `SETTLE_FRAMES` frames, keeps the next, and limits the wait
  with a monotonic clock;
- maps the frame's planes read-only, checks every plane against the mapped
  size, and compresses with libjpeg (`jpeg_write_raw_data`, 4:2:0). libjpeg
  errors return through `setjmp`/`longjmp` as a code, never `exit`;
- hands the JPEG to an `ImageSink` in 64 KiB chunks from a buffer owned by
  the object. The component's sink writes each chunk to the file.

libcamera requires C++17, uses the standard library and allocates
internally; this is confined to `LibcameraCamera.cpp`, which is compiled
with `-std=c++17`. The component itself is C++14 and allocates nothing.
libcamera allocates frame buffers at `start` of every capture and frees
them at `stop`.

### 3.3 Build

`RPICAMERA_BACKEND` (CMake cache): `AUTO` (default) uses libcamera when
`libcamera` and `libjpeg` development files are found, else builds
`NoCamera`; `LIBCAMERA` fails the build when they are not found; `NONE`
builds `NoCamera`. `RPICAMERA_SYSROOT` names a directory with the unpacked
`libcamera-dev` and `libjpeg62-turbo-dev` packages for a build host that
has neither installed. On Raspberry Pi OS:
`sudo apt install libcamera-dev libjpeg62-turbo-dev`.

### 3.4 Topology

```fpp
instance rpiCamera: RpiCamera.RpiCameraManager base id 0x10008000 \
  queue size 5 stack size 1048576 priority 30 \
{
  phase Fpp.ToCpp.Phases.configComponents """
  rpiCamera.configure(RpiCamera::getCamera());
  """
}
```

- Connect commands, events, telemetry, parameters, time and health.
- The component thread does not answer a ping during a capture. Set the
  `Svc.Health` limits of the instance above the longest capture:
  `FRAME_TIMEOUT` plus about 2 s for start, encoding and the file.
- The process needs access to the camera devices (group `video` on
  Raspberry Pi OS).
- The command string argument is limited by `FW_CMD_STRING_MAX_SIZE` of
  the project (40 characters by default); raise it for longer paths.

## 4. Interface

### 4.1 Command

| Command | Argument | Description |
| --- | --- | --- |
| `TAKE_IMAGE` | `fileName`: string | Capture one image and write it to `fileName` as a JPEG. An existing file is replaced. |

### 4.2 Parameters

Read at the start of each capture; a change applies to the next capture.

| Parameter | Type | Default | Range | Meaning |
| --- | --- | --- | --- | --- |
| `IMAGE_WIDTH` | U32 | 1920 | even, 2 to 65500 | Width in pixels. The camera must provide the size. |
| `IMAGE_HEIGHT` | U32 | 1080 | even, 2 to 65500 | Height in pixels. |
| `JPEG_QUALITY` | U8 | 90 | 1 to 100 | libjpeg quality. |
| `EXPOSURE_TIME` | U32 | 0 | 0 to 2147483647 | Microseconds; 0: automatic exposure. |
| `ANALOG_GAIN` | F32 | 0.0 | 0.0, or 1.0 and above | Sensor gain; 0.0: automatic. |
| `BRIGHTNESS` | F32 | 0.0 | -1.0 to 1.0 | 0.0: unchanged. |
| `CONTRAST` | F32 | 1.0 | 0.0 to 32.0 | 1.0: unchanged. |
| `SATURATION` | F32 | 1.0 | 0.0 to 32.0 | 1.0: unchanged; 0.0: greyscale. |
| `SHARPNESS` | F32 | 1.0 | 0.0 to 16.0 | 1.0: normal. |
| `SETTLE_FRAMES` | U32 | 10 | any | Frames discarded before the kept one. |
| `FRAME_TIMEOUT` | U32 | 10000 | 1 to 60000 | Milliseconds to wait for the kept frame. |

The ranges are those of the libcamera controls and of JPEG. The camera may
narrow them (for example the largest gain or exposure of a sensor); a value
the camera does not take fails the capture at `START` or is clamped by the
camera pipeline. With `EXPOSURE_TIME` and `ANALOG_GAIN` both set, automatic
exposure is off and few settle frames are needed.

### 4.3 Events

| Event | Severity | Arguments | When |
| --- | --- | --- | --- |
| `CaptureStarted` | activity low | fileName | `TAKE_IMAGE` accepted |
| `ImageCaptured` | activity high | fileName, width, height, size | File written |
| `CaptureFailed` | warning high | reason, step, code | `TAKE_IMAGE` failed |
| `InvalidSetting` | warning low | setting | A parameter is outside its range (before `CaptureFailed`) |

`code` is the negative `errno` of the failing libcamera call, the libjpeg
message code at `ENCODE`, the `Os::File::Status` at `FILE_OPEN` and
`FILE_WRITE`, else 0.

### 4.4 Telemetry

| Channel | Type | Meaning |
| --- | --- | --- |
| `ImagesCaptured` | U32 | Images captured and written since start |
| `CaptureFailures` | U32 | `TAKE_IMAGE` commands that failed since start, refused ones included |
| `LastImageSize` | FwSizeType | Size of the last image file in bytes |

### 4.5 Ports

| Port | Kind | Type | Use |
| --- | --- | --- | --- |
| `pingIn` | async input | `Svc.Ping` | Health ping |
| `pingOut` | output | `Svc.Ping` | Health ping reply |
| `capture` | internal | | One capture, on the component thread |

Plus the standard command, event, telemetry, parameter and time ports.

## 5. Failure handling

| Condition | Reason | Step | File left |
| --- | --- | --- | --- |
| Capture in progress | `BUSY` | `RECEIVE` | untouched |
| Parameter out of range | `INVALID_SETTING` | `SETTINGS` | untouched |
| No camera listed | `NO_CAMERA` | `DETECT` | untouched |
| Camera busy or failing | `CAMERA_ERROR` | `OPEN` to `FRAME` | untouched |
| Size or control not provided | `CAMERA_ERROR` | `CONFIGURE`, `START` | untouched |
| No frame in time | `TIMEOUT` | `FRAME` | untouched |
| Path missing, no permission | `FILE_ERROR` | `FILE_OPEN` | none |
| Encoder failure | `CAMERA_ERROR` | `ENCODE` | removed |
| No space, write error | `FILE_ERROR` | `FILE_WRITE` | removed |

"untouched": an existing file of that name keeps its content.

## 6. Limits

- One camera, the first libcamera lists.
- `FRAME_TIMEOUT` bounds the wait for frames. Calls into libcamera
  (`open`, `start`, `stop`) are not bounded by the component; the health
  ping detects a call that does not return.
- A camera detached during a capture ends it with `TIMEOUT` or
  `CAMERA_ERROR`, depending on when libcamera notices.
- The file name is used as given: no directory is created and no path
  restriction is applied beyond those of `Os::File`.

## 7. Tests

### 7.1 Unit tests (`test/ut`)

Run without a camera: a scripted `Camera` (`FakeCamera`) takes the place of
libcamera; files are real files in a temporary directory.

| Test | Requirements |
| --- | --- |
| `NominalCapture` | 001, 011, 012, 013, 014 |
| `DefaultSettings` | 003 |
| `SettingsApplied` | 003 |
| `InvalidSettings` | 004 |
| `SettingLimits` | 003, 004 |
| `NoCamera` | 005, 012, 017 |
| `CameraErrors` | 006, 009, 012 |
| `FrameTimeout` | 007 |
| `FileOpenFailure` | 008, 009 |
| `FileWriteFailure` | 008, 009 |
| `EmptyImage` | 006, 009 |
| `Overwrite` | 001 |
| `BusyDuringCapture` | 010, 011 |
| `QueueFull` | 010, 011 |
| `RecoveryAfterFailure` | 012 |
| `RepeatedCaptures` | 012, 014 |
| `Telemetry` | 014 |
| `Ping` | 015 |
| `RandomSequences` | 011, 012, 014 |

### 7.2 Integration tests (`test/int`)

`test/int/rpi_camera_manager_test.py` runs against a deployment that holds
an `RpiCameraManager` instance, on a Raspberry Pi with a camera, through
the F Prime integration test API. See `test/int/README.md`.

| Test | Requirements |
| --- | --- |
| `test_take_image` | 001, 013, 014 |
| `test_repeated_captures` | 012, 014 |
| `test_parameters_apply` | 003 |
| `test_invalid_setting` | 004 |
| `test_bad_path` | 008, 009, 012 |
