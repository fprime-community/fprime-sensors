# RpiCameraManager integration tests

`rpi_camera_manager_test.py` uses the F Prime integration test API
(`fprime_gds.common.testing_fw`). It needs:

- a Raspberry Pi with a camera libcamera lists (`rpicam-hello --list-cameras`),
- a deployment with one `RpiCamera.RpiCameraManager` instance, built with
  `RPICAMERA_BACKEND=LIBCAMERA`, running on the Pi,
- a ground system connected to it (`fprime-gds`, or `fprime-yamcs` with the
  GDS `yamcs` data transport).

```sh
pytest rpi_camera_manager_test.py --dictionary <deployment dictionary .json> \
    --rpicam-instance <Deployment>.rpiCamera --rpicam-dir /tmp
```

`--rpicam-dir` is a writable directory on the Pi. Keep it short: the file
name is a command string argument (`FW_CMD_STRING_MAX_SIZE`, 40 characters
by default).

The tests check events, telemetry and command responses. They do not read
the files. To check the files on the Pi afterwards:

```sh
file /tmp/rpicam-int*.jpg     # "JPEG image data ... 1920x1080" and so on
ls /tmp/rpicam-int-bad.jpg    # must not exist
```

Not covered here, checked by hand on the bench (see the SDD, section 7):
camera detached (`NO_CAMERA`), camera held by another process
(`CAMERA_ERROR` at `OPEN`), full storage.
