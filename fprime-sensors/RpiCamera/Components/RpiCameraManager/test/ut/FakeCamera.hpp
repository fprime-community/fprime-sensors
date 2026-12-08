// ======================================================================
// \title  FakeCamera.hpp
// \brief  Camera substitute of the RpiCameraManager unit tests
// ======================================================================

#ifndef RpiCamera_FakeCamera_HPP
#define RpiCamera_FakeCamera_HPP

#include <functional>

#include "fprime-sensors/RpiCamera/Components/RpiCameraManager/Camera.hpp"

namespace RpiCamera {

//! Scripted camera: records every call, fails the call the test names
class FakeCamera final : public Camera {
public:
  //! What a faulty camera interface reports as the size of the image
  enum class Lie : U8 { NONE, MORE_THAN_CAPACITY };
  enum Call : U8 {
    DETECT,
    OPEN,
    CONFIGURE,
    START,
    WAIT_FRAME,
    ENCODE,
    STOP,
    CLOSE,
    NUM_CALLS
  };
  static constexpr U32 LOG_CAPACITY = 64;

  FakeCamera() { this->setNominal(); }

  //! Every call succeeds; the image is 54321 bytes of 0xA5
  void setNominal() {
    for (U32 i = 0; i < NUM_CALLS; i++) {
      this->status[i] = Status::OK;
      this->code[i] = 0;
    }
    this->imageSize = 54321;
    this->fill = 0xA5;
    this->onWaitFrame = nullptr;
    this->lie = Lie::NONE;
    this->frameInfo = {8333, 1.75F};
  }

  void clearLog() { this->logSize = 0; }

  Status detect(I32 &errorCode) override {
    return this->call(DETECT, errorCode);
  }
  Status open(I32 &errorCode) override { return this->call(OPEN, errorCode); }
  Status configure(const CameraSettings &cameraSettings,
                   I32 &errorCode) override {
    this->settings = cameraSettings;
    return this->call(CONFIGURE, errorCode);
  }
  Status start(I32 &errorCode) override { return this->call(START, errorCode); }
  Status waitFrame(U32 timeoutMs, U32 settle, FrameInfo &frame,
                   I32 &errorCode) override {
    this->frameTimeout = timeoutMs;
    this->settleFrames = settle;
    frame = this->frameInfo;
    if (this->onWaitFrame) {
      this->onWaitFrame();
    }
    return this->call(WAIT_FRAME, errorCode);
  }
  Status encode(U8 jpegQuality, U8 *data, FwSizeType capacity, FwSizeType &size,
                I32 &errorCode) override {
    this->quality = jpegQuality;
    this->encodeData = data;
    this->encodeCapacity = capacity;
    const Status result = this->call(ENCODE, errorCode);
    if (result != Status::OK) {
      return result;
    }
    if (this->imageSize > capacity) {
      return Status::TOO_LARGE;
    }
    for (FwSizeType i = 0; i < this->imageSize; i++) {
      data[i] = this->fill;
    }
    size = this->reportedSize(capacity);
    return Status::OK;
  }
  void stop() override { this->record(STOP); }
  void close() override { this->record(CLOSE); }

  // Script
  Status status[NUM_CALLS];          //!< What each call returns
  I32 code[NUM_CALLS];               //!< Code a failing call reports
  FwSizeType imageSize;              //!< Bytes encode writes
  U8 fill;                           //!< Value of every image byte
  std::function<void()> onWaitFrame; //!< Runs inside waitFrame
  Lie lie;             //!< Makes encode report a size it did not write
  FrameInfo frameInfo; //!< What waitFrame reports about the kept frame

  // Record
  Call log[LOG_CAPACITY] = {};
  U32 logSize = 0;
  CameraSettings settings = {};
  U8 quality = 0;
  U32 settleFrames = 0;
  U32 frameTimeout = 0;
  U8 *encodeData = nullptr;      //!< Memory the last encode was given
  FwSizeType encodeCapacity = 0; //!< Size of that memory

private:
  FwSizeType reportedSize(FwSizeType capacity) const {
    return (this->lie == Lie::MORE_THAN_CAPACITY) ? (capacity + 1)
                                                  : this->imageSize;
  }
  void record(Call which) {
    if (this->logSize < LOG_CAPACITY) {
      this->log[this->logSize] = which;
      this->logSize++;
    }
  }
  Status call(Call which, I32 &errorCode) {
    this->record(which);
    if (this->status[which] != Status::OK) {
      errorCode = this->code[which];
    }
    return this->status[which];
  }
};

} // namespace RpiCamera

#endif
