# RpiCamera::RpiCameraManager

## 1. Purpose and scope

`RpiCameraManager` captures still images from a Raspberry Pi camera (CSI
camera modules such as the Camera Module 3 / IMX708) on Linux. Each
`TAKE_IMAGE` command captures one frame, encodes it as a JPEG and emits it
as an F Prime data product. The component writes no file: storing,
cataloguing and downlinking the product is the work of the standard data
product services (`Svc.DpManager`, `Svc.BufferAccumulator`, `Svc.DpWriter`,
`Svc.DpCatalog`).

The camera is driven through the libcamera library and the frame is encoded
with libjpeg, both called in-process. The component runs no command-line
tool (`rpicam-still`, `libcamera-still`) and does not use OpenCV.

Out of scope: video, raw (DNG) capture, autofocus control, and more than one
camera (the first camera libcamera lists is used).

| File | Responsibility |
| --- | --- |
| `RpiCameraManager.fpp` | Command, parameters, events, telemetry, ports, data product |
| `RpiCameraManager.cpp` | Capture sequence, parameter checks, container, F Prime handlers |
| `Camera.hpp` | `Camera` interface between the component and the camera library |
| `LibcameraCamera.cpp` | `Camera` on libcamera and libjpeg (the only file that includes them) |
| `NoCamera.cpp` | `Camera` of a build without libcamera: lists no camera |
| `../../Subtopology` | Subtopology with the camera; optional data product buffer configuration |

## 2. Requirements

| ID | Requirement | Rationale | Verification |
| --- | --- | --- | --- |
| RPICAM-001 | On `TAKE_IMAGE` the component shall capture one frame from the camera, encode it as a baseline JPEG and send it as one data product container. | The purpose of the component. An image is data handled by the data product services, not a file the component names. | Unit test, hardware test |
| RPICAM-002 | The component shall use the camera through a library interface in its own process; it shall start no other program and shall not use OpenCV. | Starting programs is unbounded in time and memory and hides errors; OpenCV is a large dependency. | Inspection, hardware test |
| RPICAM-003 | Image width, image height, JPEG quality, exposure time, analog gain, brightness, contrast, saturation, sharpness, the number of settle frames, the frame timeout and the image size limit shall be parameters, read at the start of every capture. | Camera properties are set in operation, without a new build or a restart. | Unit test, hardware test |
| RPICAM-004 | A capture shall fail with reason `INVALID_SETTING`, without using the camera or requesting a container, when a parameter is outside the range of section 4; an `InvalidSetting` event shall name each such parameter. | A value from the ground is not trusted; the operator learns which value to correct. | Unit test, hardware test |
| RPICAM-005 | A capture shall fail with reason `NO_CAMERA` when the camera library lists no camera. | A detached camera is the most likely fault and is told apart from other faults. | Unit test |
| RPICAM-006 | A capture shall fail with reason `CAMERA_ERROR`, the step and the library return code when a camera or JPEG library call fails or the frame is in error or incomplete. | The step and code locate the fault. | Unit test, hardware test |
| RPICAM-007 | A capture shall fail with reason `TIMEOUT` when the kept frame has not arrived within `FRAME_TIMEOUT` milliseconds of the start of the stream. | A camera that delivers no frame must not hold the component. | Unit test |
| RPICAM-008 | A capture shall fail with reason `NO_CONTAINER` when no container of the requested size is obtained. | The buffers of the data product services are a fixed pool; an empty pool is told apart from camera faults. | Unit test, hardware test |
| RPICAM-009 | A capture shall fail with reason `IMAGE_TOO_LARGE` when the JPEG does not fit the container; the encoder shall write nothing outside the container. | The size of a JPEG is known only after it is encoded. | Unit test, hardware test |
| RPICAM-010 | While a capture is in progress a further `TAKE_IMAGE` shall be refused with reason `BUSY` and an `EXECUTION_ERROR` response, without disturbing the capture in progress. | There is one camera; queuing captures would use stale parameters and an unbounded queue. | Unit test |
| RPICAM-011 | Every `TAKE_IMAGE` shall receive exactly one command response: `OK` after the product is sent, else `EXECUTION_ERROR`. | Sequences wait on the response. | Unit test |
| RPICAM-012 | The camera shall be stopped and released at the end of every capture that used it, on success and on failure, and the next capture shall not depend on the result of the last. | The camera is free for other users between captures, and a fault does not persist. | Unit test, hardware test |
| RPICAM-013 | The component shall emit `CaptureStarted` when a capture is accepted, `ImageCaptured` (width, height, size) on success and `CaptureFailed` (reason, step, code) on failure. | Operators see the result of every command. | Unit test |
| RPICAM-014 | The component shall report the number of images captured, the number of failed commands and the size of the last image as telemetry, each at start and on change. | Trending without events. | Unit test |
| RPICAM-015 | The component shall answer health pings between captures. | A stuck capture is detected by `Svc.Health`. | Unit test |
| RPICAM-016 | The JPEG shall be encoded directly into the container. The component shall hold no image-sized memory of its own and shall make no image-sized copy. | A 4608 x 2592 JPEG is several megabytes; a second buffer and a copy of that size per image serve no purpose. | Inspection, unit test |
| RPICAM-017 | A build without the camera libraries shall be possible; its captures fail with `NO_CAMERA`. | Development hosts and CI have no libcamera. | Unit test (built this way) |
| RPICAM-018 | A container that was obtained and is not sent shall be returned exactly once, unchanged, to the buffer manager; a container that is sent shall not be returned by the component. | A buffer that is not returned is lost to the pool until restart. | Unit test, hardware test |
| RPICAM-019 | The container shall hold, in this order, an `ImageInfoRecord` (width, height, quality, exposure time, analog gain) and a `JpegRecord` (the JPEG), byte for byte as the generated record functions write them. | The product is decoded by standard data product tools with the dictionary. | Unit test, hardware test |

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
    participant D as DpManager
    G->>C: TAKE_IMAGE
    Note over C: guarded: busy? refuse : set busy
    C-->>G: CaptureStarted
    C->>T: capture (internal port)
    T->>T: read and check parameters
    T->>L: detect, open, configure, start, waitFrame
    T->>D: productGetOut (container for the size limit)
    T->>L: encode (into the container)
    T->>L: stop, close
    T->>D: productSendOut (container cut to the JPEG)
    T-->>G: ImageCaptured / CaptureFailed, telemetry, command response
```

- `TAKE_IMAGE` is a guarded command. Its handler, on the dispatcher's
  thread, tests and sets the busy flag under the component guard, emits
  `CaptureStarted` and sends the internal port `capture` to the component
  thread. A command that finds the flag set is refused there (`BUSY`), so
  at most one `capture` message is ever queued. A command that finds the
  queue without room (pings waiting behind a capture) is refused the same
  way. `Svc.Health` keeps at most one ping outstanding, so a queue size of
  2 or more always has room; a smaller queue asserts when the component
  starts.
- The busy flag and the two counters are written under the guard; the
  capture itself runs without it.
- The steps run in the order of the `FailStep` enumeration. The first
  failing step ends the capture; `stop` and `close` are then still called
  on the camera.
- The container is requested only after the frame is in hand, so camera
  failures take no buffer from the pool.
- The camera is open only during a capture.

### 3.2 Data product

One container, `Image`, with two records:

| Record | Type | Content |
| --- | --- | --- |
| `ImageInfoRecord` | `ImageInfo` | width, height, JPEG quality, exposure time and analog gain of the frame as the camera reports them, also when it chose them (0: not reported) |
| `JpegRecord` | `U8` array | the JPEG |

The time tag of the container is the time the product is sent.

**Container size.** The size of a JPEG is known only after it is encoded,
and the container must be requested before. The component requests room for
`IMAGE_SIZE_LIMIT` bytes of JPEG; with the parameter at 0 the limit is
`IMAGE_WIDTH x IMAGE_HEIGHT / 2 + 65536` bytes (half a byte per pixel, about
twice what quality 90 needs on the Camera Module 3). A JPEG larger than the
room in the container fails the capture with `IMAGE_TOO_LARGE`: the encoder
stops at the end of the container. After encoding, the data size is set to
what was used and the buffer is cut to the packet, so the file `DpWriter`
writes has the size of the image, not of the limit.

**Non-standard record serialization.** The generated function
`serializeRecord_JpegRecord(array, size)` copies the array into the
container. Using it would need the JPEG in a second image-sized memory
first, held by the component for nothing else, and one copy of megabytes per
image. The component instead:

1. has libjpeg encode straight into the container, at the offset the
   standard function would have copied the JPEG to;
2. writes `ImageInfoRecord` with the generated function;
3. writes the header of `JpegRecord` (record id, element count) by hand in
   front of the JPEG, and sets the data size of the container.

```text
data area: | id | ImageInfo       | id | count | JPEG ... |
           |<-- ImageInfoRecord ->|<----- JpegRecord ---->|
```

The bytes are those the generated functions produce; only the order of
writing differs. This depends on `ImageInfoRecord` being first and of fixed
size, and on the record header layout of the generated code (`FwDpIdType`
id, count as `FwSizeStoreType`). The unit test `ContainerLayout` fills a
second container with the generated functions and compares the two byte for
byte, so a change of that layout in F Prime fails the test.

The element count of `JpegRecord` is a `FwSizeStoreType`. A JPEG larger than
that type can count fails with `IMAGE_TOO_LARGE`, whatever the size of the
container. With the default configuration (64 bits) this is not reached; a
project that sets `FwSizeStoreType` to `U16` cannot store an image above
65535 bytes.

**Buffer ownership.**

| Outcome | Buffer |
| --- | --- |
| Product sent | Passed on through `productSendOut`; returned to the buffer manager by the data product services |
| Failure after the container was obtained (`IMAGE_TOO_LARGE`, encoder failure, buffer with no room) | Returned by the component through `containerReturnOut`, with the size and context it was handed out with |
| Failure before (`NO_CONTAINER` and all camera steps) | None was taken |

### 3.3 Camera interface

`Camera` (`Camera.hpp`) separates the component from the camera library.
The topology hands the component one `Camera` with
`configure(RpiCamera::getCamera())` before the component starts.
`getCamera()` returns the libcamera implementation, or `NoCamera` in a
build without libcamera. Unit tests hand in a scripted substitute.

`LibcameraCamera`:

- asks for one YUV420 stream of the requested size, with two frame buffers
  (`width x height x 1.5` bytes each, 36 MB together at 4608 x 2592, taken
  from the camera memory of the system at `START` and freed at the end of
  the capture).
  A size the camera pipeline adjusts is refused (`CAMERA_ERROR` at
  `CONFIGURE`, `-EINVAL`): the image is never silently another size;
- sets exposure time, analog gain, brightness, contrast, saturation and
  sharpness as libcamera controls when the stream starts. A fixed exposure
  time or gain also sets the exposure or gain mode to manual (libcamera 0.5
  and later ignore the value otherwise). A value that
  means "unchanged" (see section 4) is not sent. A control the camera does
  not have is refused (`CAMERA_ERROR` at `START`, `-ENOTSUP`);
- discards `SETTLE_FRAMES` frames and keeps the next. The frames arrive on
  a libcamera thread; the state shared with it is under an `Os::Mutex`, and
  the component thread polls it with `Os::Task::delay` until the frame is
  there or `FRAME_TIMEOUT` has passed. The wait is counted in 5 ms delays,
  not read from a clock: it is never shorter than `FRAME_TIMEOUT` and, under
  load, somewhat longer. Exposure time and analog gain of the kept frame
  are read from the metadata the camera attaches to it;
- maps the frame's planes read-only, checks every plane against the mapped
  size, and compresses with libjpeg (`jpeg_write_raw_data`, 4:2:0) into the
  memory it is given, through a destination manager that writes nothing
  past that memory and reports a JPEG that does not fit (`TOO_LARGE`); one
  of exactly the size of the memory fits. libjpeg
  errors return through `setjmp`/`longjmp` as a code, never `exit`.

**Standard library types.** libcamera's interface is C++17 and is expressed
in standard library types: it returns the camera as `std::shared_ptr`,
requests and the configuration as `std::unique_ptr`, and buffers as
`std::vector`. Calling it without them is not possible. They are confined to
`LibcameraCamera.cpp`, which is compiled with `-std=c++17`; the component,
the model and `Camera.hpp` are C++14 and use none. Locking and waiting use
the F Prime `Os` layer. libcamera also allocates and starts threads
internally, at `open` and `start` of every capture, and frees and joins them
at `stop` and `close`.

### 3.4 Build

`RPICAMERA_BACKEND` (CMake cache): `AUTO` (default) uses libcamera when
`libcamera` and `libjpeg` development files are found, else builds
`NoCamera`; `LIBCAMERA` fails the build when they are not found; `NONE`
builds `NoCamera`. `RPICAMERA_SYSROOT` names a directory with the unpacked
`libcamera-dev` and `libjpeg62-turbo-dev` packages for a build host that
has neither installed; when it is set, only that directory is searched. On
Raspberry Pi OS: `sudo apt install libcamera-dev libjpeg62-turbo-dev`.

Cross-compilation: the published `fprime-rpi-5-sysroot` holds neither
library. Copy `/usr/include/libcamera`, `jpeglib.h`, `jmorecfg.h`,
`jerror.h`, `jconfig.h` and the `libcamera`, `libcamera-base` and `libjpeg`
libraries of the target into a directory laid out as on the target
(`usr/include`, `usr/lib/aarch64-linux-gnu`) and generate with
`-DRPICAMERA_BACKEND=LIBCAMERA -DRPICAMERA_SYSROOT=<directory>`. The
libraries that libcamera itself needs (`libpisp`, `libudev` and others, and
the C library it was built against) are not copied: when `RPICAMERA_SYSROOT`
is set the component links with `--allow-shlib-undefined`, so they are
resolved on the target when the image starts and not checked at link time. A
library missing on the target therefore shows as a failure to start. Images
built this way with `aarch64-clang-linux` (with the published sysroot) and
with `aarch64-linux` (GNU) were run on the Raspberry Pi 5.

A `NoCamera` build fails every capture with `NO_CAMERA` at `DETECT` and
code `-ENOSYS` (-38); a detached camera gives code 0. With `AUTO`, CMake
warns when it falls back to `NoCamera` in a cross-compiled build; a native
build falls back without a warning. A deployment that flies the camera sets
`RPICAMERA_BACKEND=LIBCAMERA` (`fprime-util generate
-DRPICAMERA_BACKEND=LIBCAMERA`) so that missing libraries fail the build.
Developed and tested with libcamera 0.7 and libjpeg-turbo 2.1 (Raspberry Pi OS
trixie); libcamera has no stable API, so another version may need changes
in `LibcameraCamera.cpp`.

### 3.5 Subtopology

`RpiCamera.Subtopology` (`RpiCamera/Subtopology`) holds the camera instance
`RpiCamera.rpiCameraManager` and nothing else. It holds no `DpManager`, no
`DpWriter` and no `BufferAccumulator`: a deployment has one set of data
product services, the standard `Svc/Subtopologies/DataProducts`, and the
camera uses it.

```mermaid
flowchart LR
    subgraph RpiCamera.Subtopology
        CAM[rpiCameraManager]
    end
    subgraph DataProducts.Subtopology
        MGR[dpMgr] --> ACC[dpBufferAccumulator<br/>DRAIN]
        ACC --> WR[dpWriter]
        WR -.return.-> ACC
        ACC -.return.-> BM[dpBufferManager]
        MGR <--> BM
        WR --> CAT[dpCat]
    end
    CAM -- productGetOut --> MGR
    CAM -- productSendOut --> MGR
    CAM -. containerReturnOut .-> BM
```

In the deployment topology:

```fpp
instance RpiCamera.Subtopology
instance DataProducts.Subtopology

connections Camera {
  RpiCamera.Subtopology.productGetOut -> DataProducts.Subtopology.productGetIn
  RpiCamera.Subtopology.productSendOut -> DataProducts.Subtopology.productSendIn
  RpiCamera.Subtopology.containerReturnOut -> DataProducts.dpBufferManager.bufferSendIn
}
```

`DpManager` passes a request and a product on with the port index they
arrived on, and the standard subtopology connects index 0 only. In a
deployment with another data product producer, give the camera index 0 or
connect `dpMgr.bufferGetOut[N]` and `dpMgr.productSendOut[N]` for its index
as well. The standard subtopology exports no port for the return of an
unsent container, so `containerReturnOut` is connected to its buffer
manager by instance name, a name that is not part of that subtopology's
interface. The component asserts at start when `containerReturnOut` is not
connected.

In the deployment's `TopologyDefs.hpp` include
`fprime-sensors/RpiCamera/Subtopology/SubtopologyTopologyDefs.hpp` and
`fprime-sensors/RpiCamera/Subtopology/PingEntries.hpp`. Commands, events,
telemetry, parameters, time and health are connected by the deployment's
pattern connections.

- No image-sized copy is made on the way: `DpManager` and
  `BufferAccumulator` pass the `Fw::Buffer` on, and `DpWriter` writes the
  file from it.
- The accumulator is in `DRAIN` by default (products go straight to
  `DpWriter`). Commanded to `ACCUMULATE` it holds products, each keeping
  its buffer, until drained; captures then fail with `NO_CONTAINER` once
  the pool is empty.
- `RpiCameraConfig/RpiCameraSubtopologyConfig.fpp` holds the base id, queue
  size, stack size and priority of the instance; a project overrides it as
  it does any configuration.
- `PingEntries.hpp`: the component thread does not answer a ping during a
  capture, so the ping limits must exceed the longest capture:
  `FRAME_TIMEOUT` plus opening and starting the camera and the encode
  (about 1 s on a Raspberry Pi 5; more on a slower board or a loaded
  system, where the wait itself also runs longer). `Svc.Health` warns 24
  periods and declares the component dead 34 periods after a ping that is
  not answered. The limits (25 and 35 ping periods) cover the largest
  `FRAME_TIMEOUT`, 15 s, at 1 Hz with 9 s to spare; a deployment that pings
  faster raises them in proportion. `Svc.Health` therefore sees a camera
  call that does not return only after 24 s.
- The process needs access to the camera devices (group `video` on
  Raspberry Pi OS).

**Buffer configuration.** The buffer manager of the standard subtopology
has one bin (`DataProductsConfig.BuffMgr.dpBufferStoreSize` x
`dpBufferStoreCount`), and its default buffer of 10000 bytes holds no
image. `Subtopology/DataProductsConfig` is a configuration override of the
standard subtopology with that bin at 4 buffers of 8 MiB (32 MiB taken at
start), enough for the automatic limit of a 4608 x 2592 image. It is not
applied by default, because the configuration of the data product services
belongs to the project. A project either adds

```cmake
add_fprime_subdirectory("<fprime-sensors>/RpiCamera/Subtopology/DataProductsConfig")
```

before its deployment, or sets the two constants in its own
`DataProductsConfig.fpp`. Size the buffer for the largest image the
deployment takes: `IMAGE_SIZE_LIMIT` (or the automatic limit) plus the record
and container overhead (less than 256 bytes). The pool is shared by every
data product producer of the deployment: a request of any size takes one
8 MiB buffer until its product is written. Because there is one bin, a 640 x 480
image takes a buffer as large as a full-resolution one until it is written;
bins per image size need a change to the standard subtopology.

## 4. Interface

### 4.1 Command

| Command | Argument | Description |
| --- | --- | --- |
| `TAKE_IMAGE` | none | Capture one image and emit it as a data product. |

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
| `SETTLE_FRAMES` | U32 | 10 | 0 to 1000 | Frames discarded before the kept one. |
| `FRAME_TIMEOUT` | U32 | 10000 | 1 to 15000 | Milliseconds to wait for the kept frame. The upper end keeps a capture below the health ping limits (section 3.5). |
| `IMAGE_SIZE_LIMIT` | U32 | 0 | 0, or 1024 to 67108864 | Largest JPEG in bytes the container is requested for; 0: `IMAGE_WIDTH x IMAGE_HEIGHT / 2 + 65536`. |

The ranges are those of the libcamera controls and of JPEG. The camera may
narrow them (for example the largest gain or exposure of a sensor); a value
the camera does not take fails the capture at `START` or is clamped by the
camera pipeline. With `EXPOSURE_TIME` and `ANALOG_GAIN` both set, automatic
exposure is off and few settle frames are needed.

`SETTLE_FRAMES + 1` frames must arrive within `FRAME_TIMEOUT`, and a frame
lasts at least its exposure time. A fixed `EXPOSURE_TIME` above about
`FRAME_TIMEOUT / (SETTLE_FRAMES + 1)`, or more settle frames than the camera
delivers in `FRAME_TIMEOUT` (about 450 in 15 s at 30 frames per second),
passes the range check and ends the capture with `TIMEOUT` at `FRAME` after
the full wait. For a long exposure set `SETTLE_FRAMES` to 0; an exposure of
15 s or more cannot be taken.

### 4.3 Events

| Event | Severity | Arguments | When |
| --- | --- | --- | --- |
| `CaptureStarted` | activity low | none | `TAKE_IMAGE` accepted |
| `ImageCaptured` | activity high | width, height, size | Product sent |
| `CaptureFailed` | warning high | reason, step, code | `TAKE_IMAGE` failed |
| `InvalidSetting` | warning low | setting | A parameter is outside its range (before `CaptureFailed`) |

`code` is 0 when no library call or frame check failed. A negative value is
a negative `errno`: the return of the failing libcamera call, or one the
camera interface sets itself (`-EINVAL`: size adjusted by the pipeline, or
frame planes missing or short; `-ENOTSUP`: control not provided; `-EIO`:
frame in error, or rows not taken by the encoder; `-EINTR`: the wait for
the frame could not sleep; `-ENOSYS`: built without the camera libraries).
A positive value, at `ENCODE` only, is the libjpeg message code.

### 4.4 Telemetry

| Channel | Type | Meaning |
| --- | --- | --- |
| `ImagesCaptured` | U32 | Images captured and sent as data products since start |
| `CaptureFailures` | U32 | `TAKE_IMAGE` commands that failed since start, refused ones included |
| `LastImageSize` | FwSizeType | Size of the last JPEG in bytes |

### 4.5 Ports

| Port | Kind | Type | Use |
| --- | --- | --- | --- |
| `pingIn` | async input | `Svc.Ping` | Health ping |
| `pingOut` | output | `Svc.Ping` | Health ping reply |
| `productGetOut` | product get | `Fw.DpGet` | Requests the container |
| `productSendOut` | product send | `Fw.DpSend` | Sends the filled container |
| `containerReturnOut` | output | `Fw.BufferSend` | Returns the buffer of a container that is not sent |
| `capture` | internal | | One capture, on the component thread |

Plus the standard command, event, telemetry, parameter and time ports.

### 4.6 Data product

See section 3.2.

## 5. Failure handling

| Condition | Reason | Step | Container |
| --- | --- | --- | --- |
| Capture in progress, or no room in the component queue | `BUSY` | `RECEIVE` | not requested |
| Parameter out of range | `INVALID_SETTING` | `SETTINGS` | not requested |
| No camera listed, or built without the camera libraries | `NO_CAMERA` | `DETECT` | not requested |
| Camera library does not start | `CAMERA_ERROR` | `DETECT` | not requested |
| Camera busy or failing | `CAMERA_ERROR` | `OPEN` to `FRAME` | not requested |
| Size or control not provided | `CAMERA_ERROR` | `CONFIGURE`, `START` | not requested |
| No frame in time | `TIMEOUT` | `FRAME` | not requested |
| No buffer of the size in the pool | `NO_CONTAINER` | `CONTAINER` | none obtained |
| Buffer handed out with no room for an image | `NO_CONTAINER` | `CONTAINER` | returned |
| JPEG larger than the container, or than `FwSizeStoreType` can count | `IMAGE_TOO_LARGE` | `ENCODE` | returned |
| Encoder failure | `CAMERA_ERROR` | `ENCODE` | returned |

No failed capture sends a product. Failures after the product is sent
(storage full, directory missing) are reported by `Svc.DpWriter`, not by
this component.

## 6. Limits

- One camera, the first libcamera lists.
- `FRAME_TIMEOUT` bounds the wait for frames. Calls into libcamera
  (`open`, `start`, `stop`) are not bounded by the component; the health
  ping detects a call that does not return.
- A camera detached during a capture ends it with `TIMEOUT` or
  `CAMERA_ERROR`, depending on when libcamera notices.
- The frame wait polls every 5 ms, so a frame is noticed up to 5 ms late.
- No ping is answered during a capture (section 3.5): the ranges of
  `FRAME_TIMEOUT` and the ping limits belong together.
- Memory: the component holds none of image size. During a capture
  libcamera holds two frame buffers (section 3.3) and the container comes
  from the pool of the data product services.
- libcamera allocates and starts threads at every capture; the camera is
  opened and closed per capture so that it is free between captures
  (RPICAM-012).
- `ImageCaptured` and the `OK` response mean the product was sent, not that
  it is on storage: `DpWriter` reports the file (`FileWritten`) or its
  failure.
- One bin in the standard buffer manager (section 3.5).

## 7. Tests

### 7.1 Unit tests (`test/ut`)

Run without a camera: a scripted `Camera` (`FakeCamera`) takes the place of
libcamera, and the tester takes the place of `DpManager` and its buffer
manager: it hands out a buffer between two guard areas and checks after
every capture that nothing was written outside it.

| Test | Requirements |
| --- | --- |
| `NominalCapture` | 001, 011, 012, 013, 014, 016, 018, 019 |
| `DefaultSettings` | 003 |
| `SettingsApplied` | 003, 019 |
| `InvalidSettings` | 004 |
| `SettingLimits` | 003, 004 |
| `NoCamera` | 005, 012, 017 |
| `CameraErrors` | 006, 012, 018 |
| `FrameTimeout` | 007 |
| `NoContainer` | 008, 012 |
| `ShortContainer` | 008, 016, 018 |
| `ImageTooLarge` | 009, 018 |
| `ImageSizeLimit` | 003 |
| `EmptyImage` | 006, 018 |
| `OversizedReport` | 006, 018 |
| `ContainerLayout` | 019 |
| `BusyDuringCapture` | 010, 011 |
| `QueueFull` | 010, 011 |
| `RepeatedCaptures` | 012, 014 |
| `Telemetry` | 014 |
| `Ping` | 015 |
| `RandomSequences` | 011, 012, 014, 018 |

The JPEG encoder and its bounded destination are in `LibcameraCamera.cpp`
and are exercised on hardware only (`test_image_too_large`).

### 7.2 Integration tests (`test/int`)

`test/int/rpi_camera_manager_test.py` runs against a deployment that holds
`RpiCamera.Subtopology` and the standard `DataProducts` subtopology, on a
Raspberry Pi with a camera, through the F Prime integration test API. See
`test/int/README.md`.

| Test | Requirements |
| --- | --- |
| `test_take_image` | 001, 013, 014 |
| `test_image_sizes` | 001, 003 |
| `test_repeated_captures` | 012, 014, 018 |
| `test_parameters_apply` | 003 |
| `test_invalid_setting` | 004 |
| `test_image_too_large` | 009, 012, 018 |
| `test_accumulate_and_drain` | 008, 012, 018 |
