# RpiCamera

Still-image capture from a Raspberry Pi camera through libcamera and
libjpeg, with no command-line tool and no OpenCV.

- [`RpiCameraManager`](Components/RpiCameraManager/docs/sdd.md): `TAKE_IMAGE`
  captures one JPEG and emits it as a data product; image size, JPEG
  quality, exposure, gain and tone controls are parameters.
- `Subtopology`: the camera instance, to be connected to the standard
  `Svc/Subtopologies/DataProducts` subtopology of the deployment, and an
  optional configuration of that subtopology with image-sized buffers
  (SDD, section 3.5).

Build needs `libcamera-dev` and `libjpeg62-turbo-dev` (Raspberry Pi OS);
without them the component builds with no camera and every capture fails
with `NO_CAMERA`.
