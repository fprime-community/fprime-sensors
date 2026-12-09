# RpiCameraManager integration tests

`rpi_camera_manager_test.py` uses the F Prime integration test API
(`fprime_gds.common.testing_fw`). It needs:

- a Raspberry Pi with a camera libcamera lists (`rpicam-hello --list-cameras`),
- a deployment with `RpiCamera.Subtopology` connected to the standard
  `DataProducts` subtopology (SDD, section 3.5), with data product buffers
  that hold an image, built with `RPICAMERA_BACKEND=LIBCAMERA`, running on
  the Pi with a writable data product directory,
- a ground system connected to it (`fprime-gds`, or `fprime-yamcs` with the
  GDS `yamcs` data transport),
- nothing else producing data products while the tests run.

```sh
pytest rpi_camera_manager_test.py --dictionary <deployment dictionary .json> \
    [--rpicam-instance RpiCamera.rpiCameraManager] [--rpicam-dp-prefix DataProducts] \
    [--rpicam-buffers 4]
```

`--rpicam-buffers` is `dpBufferStoreCount` of the deployment; it must be at
most `BufferAccumulator.maxNumBuffers`.

The tests check events, telemetry and command responses, among them the
`FileWritten` event of `DpWriter` for every image. They do not read the
product files. To check those, fetch them from the data product directory
of the deployment (`DataProductsConfig.Paths.dpDir`) and run
`python3 extract_jpeg.py <file.fdp>`. It needs no dictionary: it checks the two
hashes of the container, prints the `ImageInfoRecord` and writes the JPEG
next to the product file.

Not covered here: camera detached (`NO_CAMERA`), camera held by another
process (`CAMERA_ERROR` at `OPEN`), full storage (reported by `DpWriter`).
