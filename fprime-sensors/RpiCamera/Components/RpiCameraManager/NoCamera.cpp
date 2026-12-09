// ======================================================================
// \title  NoCamera.cpp
// \brief  Camera interface of a build without libcamera: lists no camera
// ======================================================================

#include <cerrno>

#include "fprime-sensors/RpiCamera/Components/RpiCameraManager/Camera.hpp"

namespace RpiCamera {

namespace {

class NoCamera final : public Camera {
public:
  Status detect(I32 &code) override {
    // Tells a build without the camera libraries from a detached camera
    code = -ENOSYS;
    return Status::NO_CAMERA;
  }
  Status open(I32 &code) override { return this->detect(code); }
  Status configure(const CameraSettings &settings, I32 &code) override {
    static_cast<void>(settings);
    return this->detect(code);
  }
  Status start(I32 &code) override { return this->detect(code); }
  Status waitFrame(U32 timeoutMs, U32 settleFrames, FrameInfo &frame,
                   I32 &code) override {
    static_cast<void>(timeoutMs);
    static_cast<void>(settleFrames);
    static_cast<void>(frame);
    return this->detect(code);
  }
  Status encode(U8 quality, U8 *data, FwSizeType capacity, FwSizeType &size,
                I32 &code) override {
    static_cast<void>(quality);
    static_cast<void>(data);
    static_cast<void>(capacity);
    static_cast<void>(size);
    return this->detect(code);
  }
  void stop() override {}
  void close() override {}
};

} // namespace

Camera &getCamera() {
  static NoCamera camera;
  return camera;
}

} // namespace RpiCamera
