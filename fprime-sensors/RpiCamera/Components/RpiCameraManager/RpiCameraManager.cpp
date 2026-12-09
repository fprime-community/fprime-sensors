// ======================================================================
// \title  RpiCameraManager.cpp
// \brief  cpp file for RpiCameraManager component implementation class
// ======================================================================

#include "fprime-sensors/RpiCamera/Components/RpiCameraManager/RpiCameraManager.hpp"

#include <cmath>
#include <limits>

#include "Fw/Dp/DpContainer.hpp"
#include "Fw/Types/Serializable.hpp"

namespace RpiCamera {

namespace {
constexpr U32 MAX_DIMENSION =
    65500; //!< Largest JPEG width and height (libjpeg JPEG_MAX_DIMENSION)
constexpr U8 MAX_QUALITY = 100; //!< Top of the libjpeg quality scale
constexpr U32 MAX_EXPOSURE_TIME =
    0x7FFFFFFF; //!< The camera library takes the exposure time as a signed
                //!< 32-bit value
constexpr F32 MIN_ANALOG_GAIN = 1.0F; //!< Below 1.0 the sensor would attenuate
constexpr F32 MAX_BRIGHTNESS = 1.0F;  //!< libcamera Brightness is -1.0 to 1.0
constexpr F32 MAX_CONTRAST = 32.0F;   //!< libcamera Contrast is 0.0 to 32.0
constexpr F32 MAX_SATURATION = 32.0F; //!< libcamera Saturation is 0.0 to 32.0
constexpr F32 MAX_SHARPNESS = 16.0F;  //!< libcamera Sharpness is 0.0 to 16.0
//! Milliseconds. No ping is answered during a capture: the longest capture
//! must stay below the health ping limits of the deployment. 15 s plus open,
//! start and encode stays below the WARN limit (25 periods) of
//! Subtopology/PingEntries.hpp.
constexpr U32 MAX_FRAME_TIMEOUT_MS = 15000;
//! Upper end of SETTLE_FRAMES. At 30 frames per second 1000 frames already
//! take longer than MAX_FRAME_TIMEOUT_MS; a faster sensor mode can deliver
//! them.
constexpr U32 MAX_SETTLE_FRAMES = 1000;
constexpr U32 MIN_IMAGE_SIZE_LIMIT =
    1024; //!< Below this no JPEG header and image fit
constexpr U32 MAX_IMAGE_SIZE_LIMIT =
    0x4000000; //!< 64 MiB: above any JPEG of a Raspberry Pi camera
constexpr U32 AUTO_IMAGE_SIZE_MARGIN =
    65536; //!< Added to the automatic limit: JPEG headers and small images

//! Bytes of the container data area in front of the JPEG: the ImageInfoRecord
//! record (id, value) and the header of the JpegRecord record (id, element
//! count)
constexpr FwSizeType INFO_RECORD_SIZE =
    sizeof(FwDpIdType) + ImageInfo::SERIALIZED_SIZE;
constexpr FwSizeType JPEG_RECORD_HEADER_SIZE =
    sizeof(FwDpIdType) + sizeof(FwSizeStoreType);
constexpr FwSizeType JPEG_OFFSET = INFO_RECORD_SIZE + JPEG_RECORD_HEADER_SIZE;

//! A dimension of a 4:2:0 JPEG
bool dimensionValid(U32 value) {
  return (value > 0) && (value <= MAX_DIMENSION) && ((value % 2) == 0);
}

//! lower <= value <= upper; false for NaN
bool inRange(F32 value, F32 lower, F32 upper) {
  return (value >= lower) && (value <= upper);
}
} // namespace

// ----------------------------------------------------------------------
// Component construction and destruction
// ----------------------------------------------------------------------

RpiCameraManager::RpiCameraManager(const char *const compName)
    : RpiCameraManagerComponentBase(compName), m_camera(nullptr), m_busy(false),
      m_captured(0), m_failed(0) {}

RpiCameraManager::~RpiCameraManager() {}

void RpiCameraManager::configure(Camera &camera) { this->m_camera = &camera; }

void RpiCameraManager::preamble() {
  FW_ASSERT(this->m_camera != nullptr);
  // A container that is not sent is returned through this port
  FW_ASSERT(this->isConnected_containerReturnOut_OutputPort(0));
  // Room for the capture message and the one ping Svc.Health keeps outstanding
  FW_ASSERT(this->m_queue.getDepth() >= 2,
            static_cast<FwAssertArgType>(this->m_queue.getDepth()));
  this->lock();
  this->tlmWrite_ImagesCaptured(this->m_captured);
  this->tlmWrite_CaptureFailures(this->m_failed);
  this->tlmWrite_LastImageSize(0);
  this->unLock();
}

// ----------------------------------------------------------------------
// Handler implementations
// ----------------------------------------------------------------------

void RpiCameraManager::pingIn_handler(FwIndexType portNum, U32 key) {
  this->pingOut_out(0, key);
}

void RpiCameraManager::TAKE_IMAGE_cmdHandler(FwOpcodeType opCode, U32 cmdSeq) {
  // Guarded command: the component guard is held
  // A queue without room (pings waiting behind a capture) refuses the command
  // as well: the capture message must not be the one that overflows the queue
  if (this->m_busy ||
      (this->m_queue.getMessagesAvailable() >= this->m_queue.getDepth())) {
    this->refuse(opCode, cmdSeq);
    return;
  }
  this->m_busy = true;
  this->log_ACTIVITY_LO_CaptureStarted();
  this->capture_internalInterfaceInvoke(opCode, cmdSeq);
}

void RpiCameraManager::refuse(FwOpcodeType opCode, U32 cmdSeq) {
  this->log_WARNING_HI_CaptureFailed(FailReason::BUSY, FailStep::RECEIVE, 0);
  this->m_failed++;
  this->tlmWrite_CaptureFailures(this->m_failed);
  this->cmdResponse_out(opCode, cmdSeq, Fw::CmdResponse::EXECUTION_ERROR);
}

void RpiCameraManager::capture_internalInterfaceHandler(FwOpcodeType opCode,
                                                        U32 cmdSeq) {
  FW_ASSERT(this->m_camera != nullptr);
  CaptureSettings settings = {};
  FrameInfo frame = {};
  DpContainer container;
  FwSizeType size = 0;

  StepResult result = this->readSettings(settings);
  if (result.ok) {
    result = this->acquireFrame(settings, frame);
    if (result.ok) {
      result = this->fillContainer(settings, frame, container, size);
    }
    // The camera is closed outside a capture, on success and on failure
    this->m_camera->stop();
    this->m_camera->close();
  }

  if (result.ok) {
    // The time tag of the product is the time of this call
    this->dpSend(container);
    this->log_ACTIVITY_HI_ImageCaptured(settings.camera.width,
                                        settings.camera.height, size);
  } else {
    this->log_WARNING_HI_CaptureFailed(result.reason, result.step, result.code);
  }
  this->endCapture(result.ok, size);
  this->cmdResponse_out(opCode, cmdSeq,
                        result.ok ? Fw::CmdResponse::OK
                                  : Fw::CmdResponse::EXECUTION_ERROR);
}

// ----------------------------------------------------------------------
// Steps of a capture
// ----------------------------------------------------------------------

RpiCameraManager::StepResult
RpiCameraManager::readSettings(CaptureSettings &settings) {
  // Every parameter has a default, so each read returns a value
  Fw::ParamValid valid;
  settings.camera.width = this->paramGet_IMAGE_WIDTH(valid);
  settings.camera.height = this->paramGet_IMAGE_HEIGHT(valid);
  settings.quality = this->paramGet_JPEG_QUALITY(valid);
  settings.camera.exposureTime = this->paramGet_EXPOSURE_TIME(valid);
  settings.camera.analogGain = this->paramGet_ANALOG_GAIN(valid);
  settings.camera.brightness = this->paramGet_BRIGHTNESS(valid);
  settings.camera.contrast = this->paramGet_CONTRAST(valid);
  settings.camera.saturation = this->paramGet_SATURATION(valid);
  settings.camera.sharpness = this->paramGet_SHARPNESS(valid);
  settings.settleFrames = this->paramGet_SETTLE_FRAMES(valid);
  settings.frameTimeout = this->paramGet_FRAME_TIMEOUT(valid);
  settings.imageSizeLimit = this->paramGet_IMAGE_SIZE_LIMIT(valid);

  // In the order of the Setting enumeration; every setting out of range is
  // reported
  const CameraSettings &camera = settings.camera;
  const bool inRanges[] = {
      dimensionValid(camera.width),
      dimensionValid(camera.height),
      (settings.quality >= 1) && (settings.quality <= MAX_QUALITY),
      camera.exposureTime <= MAX_EXPOSURE_TIME,
      (camera.analogGain == 0.0F) || (std::isfinite(camera.analogGain) &&
                                      (camera.analogGain >= MIN_ANALOG_GAIN)),
      inRange(camera.brightness, -MAX_BRIGHTNESS, MAX_BRIGHTNESS),
      inRange(camera.contrast, 0.0F, MAX_CONTRAST),
      inRange(camera.saturation, 0.0F, MAX_SATURATION),
      inRange(camera.sharpness, 0.0F, MAX_SHARPNESS),
      settings.settleFrames <= MAX_SETTLE_FRAMES,
      (settings.frameTimeout >= 1) &&
          (settings.frameTimeout <= MAX_FRAME_TIMEOUT_MS),
      (settings.imageSizeLimit == 0) ||
          ((settings.imageSizeLimit >= MIN_IMAGE_SIZE_LIMIT) &&
           (settings.imageSizeLimit <= MAX_IMAGE_SIZE_LIMIT)),
  };
  static_assert(FW_NUM_ARRAY_ELEMENTS(inRanges) == Setting::NUM_CONSTANTS,
                "One range check per Setting");
  bool allInRange = true;
  for (FwSizeType i = 0; i < FW_NUM_ARRAY_ELEMENTS(inRanges); i++) {
    if (!inRanges[i]) {
      this->log_WARNING_LO_InvalidSetting(static_cast<Setting::T>(i));
      allInRange = false;
    }
  }
  return allInRange
             ? success()
             : failure(FailReason::INVALID_SETTING, FailStep::SETTINGS, 0);
}

RpiCameraManager::StepResult
RpiCameraManager::acquireFrame(const CaptureSettings &settings,
                               FrameInfo &frame) {
  // Each call is a statement of its own: it writes code before cameraResult
  // reads it
  I32 code = 0;
  Camera::Status status = this->m_camera->detect(code);
  StepResult result = cameraResult(status, FailStep::DETECT, code);
  if (result.ok) {
    code = 0;
    status = this->m_camera->open(code);
    result = cameraResult(status, FailStep::OPEN, code);
  }
  if (result.ok) {
    code = 0;
    status = this->m_camera->configure(settings.camera, code);
    result = cameraResult(status, FailStep::CONFIGURE, code);
  }
  if (result.ok) {
    code = 0;
    status = this->m_camera->start(code);
    result = cameraResult(status, FailStep::START, code);
  }
  if (result.ok) {
    code = 0;
    status = this->m_camera->waitFrame(settings.frameTimeout,
                                       settings.settleFrames, frame, code);
    result = cameraResult(status, FailStep::FRAME, code);
  }
  return result;
}

RpiCameraManager::StepResult
RpiCameraManager::fillContainer(const CaptureSettings &settings,
                                const FrameInfo &frame, DpContainer &container,
                                FwSizeType &size) {
  // The size of the JPEG is known only after it is encoded: the container is
  // requested for a limit
  FwSizeType limit = settings.imageSizeLimit;
  if (limit == 0) {
    // Half a byte per pixel: about twice what quality 90 needs. Both factors
    // are at most 65500.
    limit = (static_cast<FwSizeType>(settings.camera.width) *
             settings.camera.height) /
                2 +
            AUTO_IMAGE_SIZE_MARGIN;
  }
  if (this->dpGet_Image(JPEG_OFFSET + limit, container) !=
      Fw::Success::SUCCESS) {
    return failure(FailReason::NO_CONTAINER, FailStep::CONTAINER, 0);
  }
  const Fw::Buffer buffer = container.getBuffer();
  // dpGet_Image accepted the buffer: it holds a packet with no data, and the
  // data area is what remains
  FW_ASSERT(buffer.getData() != nullptr);
  FW_ASSERT(buffer.getSize() >= Fw::DpContainer::MIN_PACKET_SIZE,
            static_cast<FwAssertArgType>(buffer.getSize()));
  const FwSizeType dataCapacity =
      buffer.getSize() - Fw::DpContainer::MIN_PACKET_SIZE;
  U8 *const data = &buffer.getData()[Fw::DpContainer::DATA_OFFSET];

  StepResult result = success();
  if (dataCapacity <= JPEG_OFFSET) {
    // A buffer manager that hands out less than was asked for
    result = failure(FailReason::NO_CONTAINER, FailStep::CONTAINER, 0);
  }

  // NON-STANDARD RECORD SERIALIZATION, ON PURPOSE.
  //
  // The standard way to fill JpegRecord is the generated function
  // container.serializeRecord_JpegRecord(array, size). It copies the array into
  // the container, so the JPEG would have to be encoded into a second
  // image-sized memory first (megabytes, held by this component for nothing
  // else) and then copied.
  //
  // Instead the JPEG is encoded straight into the container, at the place the
  // standard function would have copied it to, and the header of the record
  // (record id, element count) is written in front of it afterwards, once the
  // size is known. The bytes of the container are the same as the standard
  // functions produce, in the same order:
  //
  // clang-format off
  //   data area: | id | ImageInfo       | id | count | JPEG ... |
  //              |<-- ImageInfoRecord ->|<----- JpegRecord ---->|
  //              ^ 0                    ^ INFO_RECORD_SIZE
  //                                                  ^ JPEG_OFFSET
  // clang-format on
  //
  // What a maintainer must keep true: ImageInfoRecord is serialized first and
  // has a fixed size; the record header layout below is the one of the
  // generated serializeRecord_JpegRecord (FwDpIdType id, then the count as
  // FwSizeStoreType); the data size of the container is advanced here, as that
  // function would. The unit test ContainerLayout compares the container with
  // one filled by the standard functions.
  if (result.ok) {
    // The element count of JpegRecord is stored as FwSizeStoreType: a JPEG it
    // cannot count is too large, whatever the buffer holds
    const FwSizeType jpegCapacity = FW_MIN(
        dataCapacity - JPEG_OFFSET,
        static_cast<FwSizeType>(std::numeric_limits<FwSizeStoreType>::max()));
    I32 code = 0;
    const Camera::Status status = this->m_camera->encode(
        settings.quality, &data[JPEG_OFFSET], jpegCapacity, size, code);
    result = cameraResult(status, FailStep::ENCODE, code);
    if (result.ok && ((size == 0) || (size > jpegCapacity))) {
      // A camera interface that reports success without an image, or more than
      // fits
      result = failure(FailReason::CAMERA_ERROR, FailStep::ENCODE, 0);
    }
  }
  if (result.ok) {
    const ImageInfo info(settings.camera.width, settings.camera.height,
                         settings.quality, frame.exposureTime,
                         frame.analogGain);
    // Standard: writes the record at the start of the data area and counts it
    Fw::SerializeStatus serStatus =
        container.serializeRecord_ImageInfoRecord(info);
    FW_ASSERT(serStatus == Fw::FW_SERIALIZE_OK,
              static_cast<FwAssertArgType>(serStatus));
    FW_ASSERT(container.getDataSize() == INFO_RECORD_SIZE,
              static_cast<FwAssertArgType>(container.getDataSize()));
    // Non-standard: the header of JpegRecord, in front of the JPEG that is
    // already in place
    Fw::ExternalSerializeBuffer header(&data[INFO_RECORD_SIZE],
                                       JPEG_RECORD_HEADER_SIZE);
    const FwDpIdType recordId = container.getBaseId() + RecordId::JpegRecord;
    serStatus = header.serializeFrom(recordId);
    FW_ASSERT(serStatus == Fw::FW_SERIALIZE_OK,
              static_cast<FwAssertArgType>(serStatus));
    serStatus = header.serializeSize(size);
    FW_ASSERT(serStatus == Fw::FW_SERIALIZE_OK,
              static_cast<FwAssertArgType>(serStatus));
    container.setDataSize(JPEG_OFFSET + size);
  } else {
    // The container is not sent: its buffer goes back to the buffer manager
    Fw::Buffer unused = buffer;
    container.invalidateBuffer();
    this->containerReturnOut_out(0, unused);
  }
  return result;
}

void RpiCameraManager::endCapture(bool captured, FwSizeType size) {
  this->lock();
  if (captured) {
    this->m_captured++;
    this->tlmWrite_ImagesCaptured(this->m_captured);
    this->tlmWrite_LastImageSize(size);
  } else {
    this->m_failed++;
    this->tlmWrite_CaptureFailures(this->m_failed);
  }
  this->m_busy = false;
  this->unLock();
}

// ----------------------------------------------------------------------
// Helpers
// ----------------------------------------------------------------------

RpiCameraManager::StepResult
RpiCameraManager::cameraResult(Camera::Status status, FailStep step, I32 code) {
  switch (status) {
  case Camera::Status::OK:
    return success();
  case Camera::Status::NO_CAMERA:
    return failure(FailReason::NO_CAMERA, step, code);
  case Camera::Status::TIMEOUT:
    return failure(FailReason::TIMEOUT, step, code);
  case Camera::Status::TOO_LARGE:
    return failure(FailReason::IMAGE_TOO_LARGE, step, code);
  case Camera::Status::ERROR:
  default:
    return failure(FailReason::CAMERA_ERROR, step, code);
  }
}

RpiCameraManager::StepResult
RpiCameraManager::failure(FailReason reason, FailStep step, I32 code) {
  return StepResult{false, reason, step, code};
}

RpiCameraManager::StepResult RpiCameraManager::success() {
  // Reason, step and code are placeholders: they are not read when ok is true
  return StepResult{true, FailReason::BUSY, FailStep::RECEIVE, 0};
}

} // namespace RpiCamera
