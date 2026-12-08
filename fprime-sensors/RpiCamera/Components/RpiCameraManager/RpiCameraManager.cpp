// ======================================================================
// \title  RpiCameraManager.cpp
// \brief  cpp file for RpiCameraManager component implementation class
// ======================================================================

#include "fprime-sensors/RpiCamera/Components/RpiCameraManager/RpiCameraManager.hpp"

#include <cmath>

#include "Os/FileSystem.hpp"

namespace RpiCamera {

namespace {
constexpr U32 MAX_DIMENSION = 65500;           //!< Largest JPEG width and height (libjpeg JPEG_MAX_DIMENSION)
constexpr U8 MAX_QUALITY = 100;                //!< Top of the libjpeg quality scale
constexpr U32 MAX_EXPOSURE_TIME = 0x7FFFFFFF;  //!< The camera library takes the exposure time as a signed 32-bit value
constexpr F32 MIN_ANALOG_GAIN = 1.0F;          //!< Below 1.0 the sensor would attenuate
constexpr F32 MAX_BRIGHTNESS = 1.0F;           //!< libcamera Brightness is -1.0 to 1.0
constexpr F32 MAX_CONTRAST = 32.0F;            //!< libcamera Contrast is 0.0 to 32.0
constexpr F32 MAX_SATURATION = 32.0F;          //!< libcamera Saturation is 0.0 to 32.0
constexpr F32 MAX_SHARPNESS = 16.0F;           //!< libcamera Sharpness is 0.0 to 16.0
constexpr U32 MAX_FRAME_TIMEOUT = 60000;       //!< Keeps a capture shorter than a health ping limit can be set

//! A dimension of a 4:2:0 JPEG
bool dimensionValid(U32 value) {
    return (value > 0) && (value <= MAX_DIMENSION) && ((value % 2) == 0);
}

//! lower <= value <= upper; false for NaN
bool inRange(F32 value, F32 lower, F32 upper) {
    return (value >= lower) && (value <= upper);
}
}  // namespace

// ----------------------------------------------------------------------
// Component construction and destruction
// ----------------------------------------------------------------------

RpiCameraManager::RpiCameraManager(const char* const compName)
    : RpiCameraManagerComponentBase(compName), m_camera(nullptr), m_busy(false), m_captured(0), m_failed(0) {}

RpiCameraManager::~RpiCameraManager() {}

void RpiCameraManager::configure(Camera& camera) {
    this->m_camera = &camera;
}

void RpiCameraManager::preamble() {
    FW_ASSERT(this->m_camera != nullptr);
    this->lock();
    this->tlmWrite_ImagesCaptured(this->m_captured);
    this->tlmWrite_CaptureFailures(this->m_failed);
    this->tlmWrite_LastImageSize(0);
    this->unLock();
}

// ----------------------------------------------------------------------
// Image file
// ----------------------------------------------------------------------

RpiCameraManager::FileSink::FileSink(Os::File& file) : m_file(file), m_status(Os::File::OP_OK), m_size(0) {}

Fw::Success RpiCameraManager::FileSink::write(const U8* data, FwSizeType size) {
    FW_ASSERT(data != nullptr);
    FwSizeType written = size;
    // Not synchronized to storage chunk by chunk: writeImage flushes the whole file once
    Os::File::Status status = this->m_file.write(data, written, Os::File::WaitType::NO_WAIT);
    if ((status == Os::File::OP_OK) && (written != size)) {
        status = Os::File::OTHER_ERROR;
    }
    if (status != Os::File::OP_OK) {
        this->m_status = status;
        return Fw::Success::FAILURE;
    }
    this->m_size += size;
    return Fw::Success::SUCCESS;
}

Os::File::Status RpiCameraManager::FileSink::status() const {
    return this->m_status;
}

FwSizeType RpiCameraManager::FileSink::size() const {
    return this->m_size;
}

// ----------------------------------------------------------------------
// Handler implementations
// ----------------------------------------------------------------------

void RpiCameraManager::pingIn_handler(FwIndexType portNum, U32 key) {
    this->pingOut_out(0, key);
}

void RpiCameraManager::TAKE_IMAGE_cmdHandler(FwOpcodeType opCode, U32 cmdSeq, const Fw::CmdStringArg& fileName) {
    // Guarded command: the component guard is held
    // A queue without room (pings waiting behind a capture) refuses the command as well:
    // the capture message must not be the one that overflows the queue
    if (this->m_busy || (this->m_queue.getMessagesAvailable() >= this->m_queue.getDepth())) {
        this->refuse(opCode, cmdSeq);
        return;
    }
    this->m_busy = true;
    this->log_ACTIVITY_LO_CaptureStarted(fileName);
    this->capture_internalInterfaceInvoke(opCode, cmdSeq, fileName);
}

void RpiCameraManager::refuse(FwOpcodeType opCode, U32 cmdSeq) {
    this->log_WARNING_HI_CaptureFailed(FailReason::BUSY, FailStep::RECEIVE, 0);
    this->m_failed++;
    this->tlmWrite_CaptureFailures(this->m_failed);
    this->cmdResponse_out(opCode, cmdSeq, Fw::CmdResponse::EXECUTION_ERROR);
}

void RpiCameraManager::capture_internalInterfaceHandler(FwOpcodeType opCode,
                                                        U32 cmdSeq,
                                                        const Fw::InternalInterfaceString& fileName) {
    FW_ASSERT(this->m_camera != nullptr);
    CaptureSettings settings = {};
    FwSizeType size = 0;

    StepResult result = this->readSettings(settings);
    if (result.ok) {
        result = this->acquireFrame(settings);
        if (result.ok) {
            result = this->writeImage(fileName, settings.quality, size);
        }
        // The camera is closed outside a capture, on success and on failure
        this->m_camera->stop();
        this->m_camera->close();
    }

    if (result.ok) {
        this->log_ACTIVITY_HI_ImageCaptured(fileName, settings.camera.width, settings.camera.height, size);
    } else {
        this->log_WARNING_HI_CaptureFailed(result.reason, result.step, result.code);
    }
    this->endCapture(result.ok, size);
    this->cmdResponse_out(opCode, cmdSeq, result.ok ? Fw::CmdResponse::OK : Fw::CmdResponse::EXECUTION_ERROR);
}

// ----------------------------------------------------------------------
// Steps of a capture
// ----------------------------------------------------------------------

RpiCameraManager::StepResult RpiCameraManager::readSettings(CaptureSettings& settings) {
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

    // In the order of the Setting enumeration; every setting out of range is reported
    const CameraSettings& camera = settings.camera;
    const bool inRanges[] = {
        dimensionValid(camera.width),
        dimensionValid(camera.height),
        (settings.quality >= 1) && (settings.quality <= MAX_QUALITY),
        camera.exposureTime <= MAX_EXPOSURE_TIME,
        (camera.analogGain == 0.0F) || (std::isfinite(camera.analogGain) && (camera.analogGain >= MIN_ANALOG_GAIN)),
        inRange(camera.brightness, -MAX_BRIGHTNESS, MAX_BRIGHTNESS),
        inRange(camera.contrast, 0.0F, MAX_CONTRAST),
        inRange(camera.saturation, 0.0F, MAX_SATURATION),
        inRange(camera.sharpness, 0.0F, MAX_SHARPNESS),
        (settings.frameTimeout >= 1) && (settings.frameTimeout <= MAX_FRAME_TIMEOUT),
    };
    static_assert(FW_NUM_ARRAY_ELEMENTS(inRanges) == Setting::NUM_CONSTANTS, "One range check per Setting");
    bool allInRange = true;
    for (FwSizeType i = 0; i < FW_NUM_ARRAY_ELEMENTS(inRanges); i++) {
        if (!inRanges[i]) {
            this->log_WARNING_LO_InvalidSetting(static_cast<Setting::T>(i));
            allInRange = false;
        }
    }
    return allInRange ? success() : failure(FailReason::INVALID_SETTING, FailStep::SETTINGS, 0);
}

RpiCameraManager::StepResult RpiCameraManager::acquireFrame(const CaptureSettings& settings) {
    // Each call is a statement of its own: it writes code before cameraResult reads it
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
        status = this->m_camera->waitFrame(settings.frameTimeout, settings.settleFrames, code);
        result = cameraResult(status, FailStep::FRAME, code);
    }
    return result;
}

RpiCameraManager::StepResult RpiCameraManager::writeImage(const Fw::StringBase& fileName,
                                                          U8 quality,
                                                          FwSizeType& size) {
    Os::File file;
    const Os::File::Status openStatus =
        file.open(fileName.toChar(), Os::File::OPEN_CREATE, Os::File::OverwriteType::OVERWRITE);
    if (openStatus != Os::File::OP_OK) {
        return failure(FailReason::FILE_ERROR, FailStep::FILE_OPEN, static_cast<I32>(openStatus));
    }
    FileSink sink(file);
    I32 code = 0;
    const Camera::Status status = this->m_camera->encode(quality, sink, code);
    // The image is on storage before the capture is reported
    const Os::File::Status flushStatus = file.flush();
    file.close();

    StepResult result = cameraResult(status, FailStep::ENCODE, code);
    if (status == Camera::Status::SINK_ERROR) {
        result = failure(FailReason::FILE_ERROR, FailStep::FILE_WRITE, static_cast<I32>(sink.status()));
    } else if (result.ok && (sink.size() == 0)) {
        // A camera interface that reports success without an image
        result = failure(FailReason::CAMERA_ERROR, FailStep::ENCODE, 0);
    } else if (result.ok && (flushStatus != Os::File::OP_OK)) {
        result = failure(FailReason::FILE_ERROR, FailStep::FILE_WRITE, static_cast<I32>(flushStatus));
    }
    if (result.ok) {
        size = sink.size();
    } else {
        // No partial image is left behind; the capture already failed, so a failed removal is not reported
        static_cast<void>(Os::FileSystem::removeFile(fileName.toChar()));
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

RpiCameraManager::StepResult RpiCameraManager::cameraResult(Camera::Status status, FailStep step, I32 code) {
    switch (status) {
        case Camera::Status::OK:
            return success();
        case Camera::Status::NO_CAMERA:
            return failure(FailReason::NO_CAMERA, step, code);
        case Camera::Status::TIMEOUT:
            return failure(FailReason::TIMEOUT, step, code);
        case Camera::Status::SINK_ERROR:
            return failure(FailReason::FILE_ERROR, step, code);
        case Camera::Status::ERROR:
        default:
            return failure(FailReason::CAMERA_ERROR, step, code);
    }
}

RpiCameraManager::StepResult RpiCameraManager::failure(FailReason reason, FailStep step, I32 code) {
    return StepResult{false, reason, step, code};
}

RpiCameraManager::StepResult RpiCameraManager::success() {
    // Reason, step and code are placeholders: they are not read when ok is true
    return StepResult{true, FailReason::BUSY, FailStep::RECEIVE, 0};
}

}  // namespace RpiCamera
