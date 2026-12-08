# RpiCamera

Still-image capture from a Raspberry Pi camera through libcamera and
libjpeg, with no command-line tool and no OpenCV.

- [`RpiCameraManager`](Components/RpiCameraManager/docs/sdd.md): `TAKE_IMAGE`
  writes one JPEG file; image size, JPEG quality, exposure, gain and tone
  controls are parameters.

Build needs `libcamera-dev` and `libjpeg62-turbo-dev` (Raspberry Pi OS);
without them the component builds with no camera and every capture fails
with `NO_CAMERA`.
