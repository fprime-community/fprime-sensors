// ======================================================================
// \title  LibcameraCamera.cpp
// \brief  Camera interface on libcamera and libjpeg (Raspberry Pi OS packages)
//
// This file is compiled as C++17, which the libcamera headers need. The
// libraries allocate memory and start threads of their own during a capture.
// ======================================================================

#include <cerrno>
#include <csetjmp>
#include <cstdio>
#include <memory>
#include <sys/mman.h>
#include <unistd.h>
#include <vector>

#include <jpeglib.h>
#include <libcamera/libcamera.h>

#include "Fw/Time/TimeInterval.hpp"
#include "Os/Mutex.hpp"
#include "Os/Task.hpp"
#include "fprime-sensors/RpiCamera/Components/RpiCameraManager/Camera.hpp"

// ExposureTimeMode and AnalogueGainMode exist since libcamera 0.5
#define RPICAMERA_HAS_MODE_CONTROLS                                            \
  ((LIBCAMERA_VERSION_MAJOR > 0) || (LIBCAMERA_VERSION_MINOR >= 5))

namespace RpiCamera {

namespace {

//! libjpeg error manager that returns to the caller instead of exiting
struct JpegError {
  jpeg_error_mgr base;
  jmp_buf jump;
};

void jpegErrorExit(j_common_ptr cinfo) {
  // reinterpret_cast: libjpeg hands back the base struct, JpegError starts with
  // it
  JpegError *error = reinterpret_cast<JpegError *>(cinfo->err);
  longjmp(error->jump, 1);
}

void jpegNoMessage(j_common_ptr cinfo) { static_cast<void>(cinfo); }

//! libjpeg destination that writes the JPEG into the caller's memory and never
//! past it
struct JpegDestination {
  jpeg_destination_mgr base;
  JOCTET *data;      //!< Memory that receives the JPEG
  size_t capacity;   //!< Size of that memory
  bool full;         //!< The memory is full; libjpeg writes to spill since
  bool spillWrapped; //!< spill was filled and reused at least once
  JOCTET spill[64];  //!< Receives what does not fit; its content is discarded
};

void jpegInitDestination(j_compress_ptr cinfo) {
  // reinterpret_cast: libjpeg hands back the base struct, JpegDestination
  // starts with it
  JpegDestination *dest = reinterpret_cast<JpegDestination *>(cinfo->dest);
  dest->base.next_output_byte = dest->data;
  dest->base.free_in_buffer = dest->capacity;
}

boolean jpegEmptyOutputBuffer(j_compress_ptr cinfo) {
  // libjpeg calls this as soon as the memory it writes to is full, also when
  // the byte that filled it was the last of the JPEG. It has no way to stop an
  // encode, so what follows goes to spill, over and over. The JPEG was too
  // large when a byte went to spill; no byte is written outside the caller's
  // memory.
  // reinterpret_cast: libjpeg hands back the base struct, JpegDestination
  // starts with it
  JpegDestination *dest = reinterpret_cast<JpegDestination *>(cinfo->dest);
  if (dest->full) {
    dest->spillWrapped = true;
  }
  dest->full = true;
  dest->base.next_output_byte = dest->spill;
  dest->base.free_in_buffer = sizeof(dest->spill);
  return TRUE;
}

void jpegTermDestination(j_compress_ptr cinfo) { static_cast<void>(cinfo); }

//! One mapped plane of a frame buffer
struct Plane {
  void *mapping;      //!< Start of the mapping
  size_t mappingSize; //!< Size of the mapping
  const U8 *data;     //!< First byte of the plane
  size_t size;        //!< Size of the plane
};

constexpr unsigned int PLANES = 3; //!< Y, U, V
constexpr unsigned int MCU_LUMA_ROWS =
    16; //!< Luma rows per MCU row with 4:2:0 sampling
constexpr unsigned int NO_SETTLE = 0xFFFFFFFFU;
constexpr unsigned int FRAME_BUFFERS = 2; //!< Frame buffers of the stream
constexpr U32 USEC_PER_MSEC = 1000;
constexpr U32 FRAME_POLL_MS =
    5; //!< Period at which waitFrame looks for the kept frame

//! Round up to a multiple of MCU_LUMA_ROWS, the width of one MCU with 4:2:0
//! sampling
constexpr unsigned int mcuAligned(unsigned int value) {
  return ((value + MCU_LUMA_ROWS - 1) / MCU_LUMA_ROWS) * MCU_LUMA_ROWS;
}

class LibcameraCamera final : public Camera {
public:
  LibcameraCamera()
      : m_stream(nullptr), m_started(false), m_settings{}, m_width(0),
        m_height(0), m_stride(0), m_frames(0), m_settle(NO_SETTLE),
        m_kept(nullptr), m_keptError(false), m_keptInfo{} {}

  ~LibcameraCamera() override { this->close(); }

  Status detect(I32 &code) override {
    this->close();
    this->m_manager = std::make_unique<libcamera::CameraManager>();
    const int ret = this->m_manager->start();
    if (ret != 0) {
      code = ret;
      this->m_manager.reset();
      return Status::ERROR;
    }
    if (this->m_manager->cameras().empty()) {
      return Status::NO_CAMERA;
    }
    return Status::OK;
  }

  Status open(I32 &code) override {
    if (!this->m_manager) {
      code = -ENODEV;
      return Status::ERROR;
    }
    const auto cameras = this->m_manager->cameras();
    if (cameras.empty()) {
      // The camera detect listed is gone: an error of this step, NO_CAMERA
      // belongs to detect
      code = -ENODEV;
      return Status::ERROR;
    }
    this->m_camera = cameras[0];
    const int ret = this->m_camera->acquire();
    if (ret != 0) {
      code = ret;
      this->m_camera.reset();
      return Status::ERROR;
    }
    return Status::OK;
  }

  Status configure(const CameraSettings &settings, I32 &code) override {
    const U32 width = settings.width;
    const U32 height = settings.height;
    // 4:2:0 sampling halves both directions
    if (!this->m_camera || (width == 0) || (height == 0) ||
        ((width % 2) != 0) || ((height % 2) != 0)) {
      code = -EINVAL;
      return Status::ERROR;
    }
    this->m_config = this->m_camera->generateConfiguration(
        {libcamera::StreamRole::Viewfinder});
    if (!this->m_config || this->m_config->empty()) {
      code = -EINVAL;
      return Status::ERROR;
    }
    libcamera::StreamConfiguration &stream = this->m_config->at(0);
    stream.pixelFormat = libcamera::formats::YUV420;
    stream.size = libcamera::Size(width, height);
    stream.colorSpace = libcamera::ColorSpace::Sycc;
    // One frame is filled while another is looked at: more would only take
    // memory (a 4608 x 2592 frame is 18 MB)
    stream.bufferCount = FRAME_BUFFERS;
    const libcamera::CameraConfiguration::Status valid =
        this->m_config->validate();
    const bool asAsked =
        (stream.pixelFormat == libcamera::formats::YUV420) &&
        (stream.size.width == width) && (stream.size.height == height) &&
        // libjpeg reads whole MCUs across: each row must hold them
        (stream.stride >= mcuAligned(width));
    if ((valid == libcamera::CameraConfiguration::Invalid) || (!asAsked)) {
      code = -EINVAL;
      return Status::ERROR;
    }
    const int ret = this->m_camera->configure(this->m_config.get());
    if (ret != 0) {
      code = ret;
      return Status::ERROR;
    }
    this->m_stream = stream.stream();
    this->m_settings = settings;
    this->m_width = width;
    this->m_height = height;
    this->m_stride = stream.stride;
    return Status::OK;
  }

  Status start(I32 &code) override {
    if (!this->m_camera || (this->m_stream == nullptr)) {
      code = -EINVAL;
      return Status::ERROR;
    }
    this->m_allocator =
        std::make_unique<libcamera::FrameBufferAllocator>(this->m_camera);
    int ret = this->m_allocator->allocate(this->m_stream);
    if (ret < 0) {
      code = ret;
      return Status::ERROR;
    }
    for (const std::unique_ptr<libcamera::FrameBuffer> &buffer :
         this->m_allocator->buffers(this->m_stream)) {
      std::unique_ptr<libcamera::Request> request =
          this->m_camera->createRequest();
      if (!request) {
        code = -ENOMEM;
        return Status::ERROR;
      }
      ret = request->addBuffer(this->m_stream, buffer.get());
      if (ret != 0) {
        code = ret;
        return Status::ERROR;
      }
      this->m_requests.push_back(std::move(request));
    }
    {
      Os::ScopeLock lock(this->m_mutex);
      this->m_frames = 0;
      this->m_settle = NO_SETTLE;
      this->m_kept = nullptr;
      this->m_keptError = false;
      this->m_queueError = 0;
    }
    libcamera::ControlList controls(this->m_camera->controls());
    ret = this->setControls(controls);
    if (ret != 0) {
      code = ret;
      return Status::ERROR;
    }
    this->m_camera->requestCompleted.connect(
        this, &LibcameraCamera::requestCompleted);
    ret = this->m_camera->start(&controls);
    if (ret != 0) {
      code = ret;
      this->m_camera->requestCompleted.disconnect(
          this, &LibcameraCamera::requestCompleted);
      return Status::ERROR;
    }
    this->m_started = true;
    for (const std::unique_ptr<libcamera::Request> &request :
         this->m_requests) {
      ret = this->m_camera->queueRequest(request.get());
      if (ret != 0) {
        code = ret;
        return Status::ERROR;
      }
    }
    return Status::OK;
  }

  Status waitFrame(U32 timeoutMs, U32 settleFrames, FrameInfo &frame,
                   I32 &code) override {
    if (!this->m_started) {
      code = -EINVAL;
      return Status::ERROR;
    }
    // The frame arrives on a libcamera thread. Os::ConditionVariable has no
    // wait with a time limit, so the kept frame is polled: at most timeoutMs /
    // FRAME_POLL_MS + 1 passes of one delay each. A delay is never shorter
    // than asked, so the wait is at least timeoutMs and no clock is read.
    {
      Os::ScopeLock lock(this->m_mutex);
      this->m_settle = settleFrames;
    }
    const Fw::TimeInterval period(0, FRAME_POLL_MS * USEC_PER_MSEC);
    bool done = false;
    bool delayed = true;
    for (U32 waited = 0; (!done) && delayed && (waited < timeoutMs);
         waited += FRAME_POLL_MS) {
      delayed = (Os::Task::delay(period) == Os::Task::OP_OK);
      Os::ScopeLock lock(this->m_mutex);
      done = (this->m_kept != nullptr) || (this->m_queueError != 0);
    }
    Os::ScopeLock lock(this->m_mutex);
    if ((!delayed) && (this->m_kept == nullptr)) {
      // Without the delay the passes would end at once and look like a timeout
      code = -EINTR;
      this->m_settle = NO_SETTLE;
      return Status::ERROR;
    }
    if (this->m_queueError != 0) {
      // The stream stopped: the camera did not take a request back
      code = this->m_queueError;
      this->m_settle = NO_SETTLE;
      return Status::ERROR;
    }
    if (this->m_kept == nullptr) {
      // A frame that arrives from now on is discarded
      this->m_settle = NO_SETTLE;
      return Status::TIMEOUT;
    }
    if (this->m_keptError) {
      code = -EIO;
      return Status::ERROR;
    }
    frame = this->m_keptInfo;
    return Status::OK;
  }

  Status encode(U8 quality, U8 *data, FwSizeType capacity, FwSizeType &size,
                I32 &code) override {
    libcamera::FrameBuffer *frame = nullptr;
    {
      Os::ScopeLock lock(this->m_mutex);
      frame = this->m_keptError ? nullptr : this->m_kept;
    }
    if (frame == nullptr) {
      code = -EINVAL;
      return Status::ERROR;
    }
    Plane planes[PLANES] = {};
    Status status = this->mapFrame(*frame, planes, code);
    if (status == Status::OK) {
      status = this->compress(planes, quality, data, capacity, size, code);
    }
    unmapFrame(planes);
    return status;
  }

  void stop() override {
    if (this->m_camera && this->m_started) {
      // Returns after every outstanding request completed: no callback runs
      // afterwards
      static_cast<void>(this->m_camera->stop());
      this->m_camera->requestCompleted.disconnect(
          this, &LibcameraCamera::requestCompleted);
    }
    this->m_started = false;
    {
      Os::ScopeLock lock(this->m_mutex);
      this->m_kept = nullptr;
      this->m_keptError = false;
      this->m_queueError = 0;
      this->m_settle = NO_SETTLE;
    }
    this->m_requests.clear();
    if (this->m_allocator && (this->m_stream != nullptr)) {
      static_cast<void>(this->m_allocator->free(this->m_stream));
    }
    this->m_allocator.reset();
  }

  void close() override {
    this->stop();
    this->m_stream = nullptr;
    this->m_config.reset();
    if (this->m_camera) {
      static_cast<void>(this->m_camera->release());
      this->m_camera.reset();
    }
    if (this->m_manager) {
      this->m_manager->stop();
      this->m_manager.reset();
    }
  }

private:
  //! Put the settings that differ from the camera's own choice into the
  //! controls. Returns 0, or -ENOTSUP when the camera does not have a control
  //! that is asked for.
  int setControls(libcamera::ControlList &controls) const {
    const libcamera::ControlInfoMap &supported = this->m_camera->controls();
    const CameraSettings &settings = this->m_settings;
    bool missing = false;
    if (settings.exposureTime != 0) {
      missing =
          missing || (supported.find(&libcamera::controls::ExposureTime) ==
                      supported.end());
      controls.set(libcamera::controls::ExposureTime,
                   static_cast<int32_t>(settings.exposureTime));
#if RPICAMERA_HAS_MODE_CONTROLS
      // Since libcamera 0.5 a fixed exposure time is ignored while the exposure
      // mode is automatic
      if (supported.find(&libcamera::controls::ExposureTimeMode) !=
          supported.end()) {
        controls.set(libcamera::controls::ExposureTimeMode,
                     libcamera::controls::ExposureTimeModeManual);
      }
#endif
    }
    if (settings.analogGain != 0.0F) {
      missing =
          missing || (supported.find(&libcamera::controls::AnalogueGain) ==
                      supported.end());
      controls.set(libcamera::controls::AnalogueGain, settings.analogGain);
#if RPICAMERA_HAS_MODE_CONTROLS
      if (supported.find(&libcamera::controls::AnalogueGainMode) !=
          supported.end()) {
        controls.set(libcamera::controls::AnalogueGainMode,
                     libcamera::controls::AnalogueGainModeManual);
      }
#endif
    }
    if (settings.brightness != 0.0F) {
      missing = missing || (supported.find(&libcamera::controls::Brightness) ==
                            supported.end());
      controls.set(libcamera::controls::Brightness, settings.brightness);
    }
    if (settings.contrast != 1.0F) {
      missing = missing || (supported.find(&libcamera::controls::Contrast) ==
                            supported.end());
      controls.set(libcamera::controls::Contrast, settings.contrast);
    }
    if (settings.saturation != 1.0F) {
      missing = missing || (supported.find(&libcamera::controls::Saturation) ==
                            supported.end());
      controls.set(libcamera::controls::Saturation, settings.saturation);
    }
    if (settings.sharpness != 1.0F) {
      missing = missing || (supported.find(&libcamera::controls::Sharpness) ==
                            supported.end());
      controls.set(libcamera::controls::Sharpness, settings.sharpness);
    }
    return missing ? -ENOTSUP : 0;
  }

  //! Runs on the camera library thread
  void requestCompleted(libcamera::Request *request) {
    if (request->status() == libcamera::Request::RequestCancelled) {
      return;
    }
    Os::ScopeLock lock(this->m_mutex);
    if (this->m_kept != nullptr) {
      return;
    }
    libcamera::FrameBuffer *buffer = request->findBuffer(this->m_stream);
    if ((this->m_settle != NO_SETTLE) && (this->m_frames >= this->m_settle) &&
        (buffer != nullptr)) {
      this->m_kept = buffer;
      this->m_keptError = !this->complete(*buffer);
      // What the camera took the frame with, also when it chose the values
      const libcamera::ControlList &metadata = request->metadata();
      const auto exposure = metadata.get(libcamera::controls::ExposureTime);
      const auto gain = metadata.get(libcamera::controls::AnalogueGain);
      this->m_keptInfo.exposureTime =
          (exposure && (*exposure > 0)) ? static_cast<U32>(*exposure) : 0;
      this->m_keptInfo.analogGain = gain ? static_cast<F32>(*gain) : 0.0F;
      return;
    }
    if (this->m_frames < NO_SETTLE - 1) {
      this->m_frames++;
    }
    request->reuse(libcamera::Request::ReuseBuffers);
    const int ret = this->m_camera->queueRequest(request);
    if (ret != 0) {
      this->m_queueError = ret;
    }
  }

  //! A frame is complete when the camera reports success and every plane is
  //! filled
  bool complete(const libcamera::FrameBuffer &buffer) const {
    const libcamera::FrameMetadata &metadata = buffer.metadata();
    if (metadata.status != libcamera::FrameMetadata::FrameSuccess) {
      return false;
    }
    const size_t chromaStride = this->m_stride / 2;
    const size_t expected[PLANES] = {static_cast<size_t>(this->m_stride) *
                                         this->m_height,
                                     chromaStride * (this->m_height / 2),
                                     chromaStride * (this->m_height / 2)};
    const auto planes = metadata.planes();
    if (planes.size() != PLANES) {
      return false;
    }
    for (unsigned int i = 0; i < PLANES; i++) {
      if (planes[i].bytesused < expected[i]) {
        return false;
      }
    }
    return true;
  }

  Status mapFrame(const libcamera::FrameBuffer &frame, Plane planes[PLANES],
                  I32 &code) const {
    const auto &framePlanes = frame.planes();
    if (framePlanes.size() != PLANES) {
      code = -EINVAL;
      return Status::ERROR;
    }
    for (unsigned int i = 0; i < PLANES; i++) {
      const libcamera::FrameBuffer::Plane &plane = framePlanes[i];
      if ((plane.offset == libcamera::FrameBuffer::Plane::kInvalidOffset) ||
          (plane.length == 0)) {
        code = -EINVAL;
        return Status::ERROR;
      }
      const size_t mappingSize =
          static_cast<size_t>(plane.offset) + plane.length;
      void *mapping = ::mmap(nullptr, mappingSize, PROT_READ, MAP_SHARED,
                             plane.fd.get(), 0);
      if (mapping == MAP_FAILED) {
        code = -errno;
        return Status::ERROR;
      }
      planes[i].mapping = mapping;
      planes[i].mappingSize = mappingSize;
      planes[i].data = static_cast<const U8 *>(mapping) + plane.offset;
      planes[i].size = plane.length;
    }
    return Status::OK;
  }

  static void unmapFrame(Plane planes[PLANES]) {
    for (unsigned int i = 0; i < PLANES; i++) {
      if (planes[i].mapping != nullptr) {
        static_cast<void>(::munmap(planes[i].mapping, planes[i].mappingSize));
        planes[i].mapping = nullptr;
      }
    }
  }

  Status compress(const Plane planes[PLANES], U8 quality, U8 *data,
                  FwSizeType capacity, FwSizeType &size, I32 &code) {
    if ((data == nullptr) || (capacity == 0)) {
      code = -EINVAL;
      return Status::ERROR;
    }
    const size_t chromaStride = this->m_stride / 2;
    const unsigned int chromaHeight = this->m_height / 2;
    if ((planes[0].size <
         static_cast<size_t>(this->m_stride) * this->m_height) ||
        (planes[1].size < chromaStride * chromaHeight) ||
        (planes[2].size < chromaStride * chromaHeight)) {
      code = -EINVAL;
      return Status::ERROR;
    }

    jpeg_compress_struct cinfo{};
    JpegError error{};
    JpegDestination dest{};
    cinfo.err = jpeg_std_error(&error.base);
    error.base.error_exit = jpegErrorExit;
    error.base.output_message = jpegNoMessage;
    if (setjmp(error.jump) != 0) {
      code = error.base.msg_code;
      jpeg_destroy_compress(&cinfo);
      return Status::ERROR;
    }
    jpeg_create_compress(&cinfo);
    dest.base.init_destination = jpegInitDestination;
    dest.base.empty_output_buffer = jpegEmptyOutputBuffer;
    dest.base.term_destination = jpegTermDestination;
    dest.data = data;
    dest.capacity = static_cast<size_t>(capacity);
    dest.full = false;
    dest.spillWrapped = false;
    cinfo.dest = &dest.base;

    cinfo.image_width = this->m_width;
    cinfo.image_height = this->m_height;
    cinfo.input_components = static_cast<int>(PLANES);
    cinfo.in_color_space = JCS_YCbCr;
    jpeg_set_defaults(&cinfo);
    jpeg_set_colorspace(&cinfo, JCS_YCbCr);
    jpeg_set_quality(&cinfo, static_cast<int>(quality), TRUE);
    cinfo.raw_data_in = TRUE;
    cinfo.comp_info[0].h_samp_factor = 2;
    cinfo.comp_info[0].v_samp_factor = 2;
    cinfo.comp_info[1].h_samp_factor = 1;
    cinfo.comp_info[1].v_samp_factor = 1;
    cinfo.comp_info[2].h_samp_factor = 1;
    cinfo.comp_info[2].v_samp_factor = 1;
    jpeg_start_compress(&cinfo, TRUE);

    JSAMPROW yRows[MCU_LUMA_ROWS] = {};
    JSAMPROW uRows[MCU_LUMA_ROWS / 2] = {};
    JSAMPROW vRows[MCU_LUMA_ROWS / 2] = {};
    JSAMPARRAY rows[PLANES] = {yRows, uRows, vRows};
    // libjpeg takes MCU_LUMA_ROWS rows per call. Rows past the image, when the
    // height is no multiple of MCU_LUMA_ROWS, repeat the last row: no read
    // leaves the planes. const_cast: libjpeg takes non-const rows and only
    // reads them.
    for (unsigned int row = 0; row < this->m_height; row += MCU_LUMA_ROWS) {
      for (unsigned int i = 0; i < MCU_LUMA_ROWS; i++) {
        const unsigned int lumaRow = FW_MIN(row + i, this->m_height - 1);
        yRows[i] = const_cast<JSAMPROW>(
            planes[0].data + static_cast<size_t>(lumaRow) * this->m_stride);
      }
      for (unsigned int i = 0; i < MCU_LUMA_ROWS / 2; i++) {
        const unsigned int chromaRow = FW_MIN(row / 2 + i, chromaHeight - 1);
        const size_t offset = static_cast<size_t>(chromaRow) * chromaStride;
        uRows[i] = const_cast<JSAMPROW>(planes[1].data + offset);
        vRows[i] = const_cast<JSAMPROW>(planes[2].data + offset);
      }
      if (jpeg_write_raw_data(&cinfo, rows, MCU_LUMA_ROWS) != MCU_LUMA_ROWS) {
        jpeg_destroy_compress(&cinfo);
        code = -EIO;
        return Status::ERROR;
      }
    }
    jpeg_finish_compress(&cinfo);
    // Too large when any byte went to spill: spill was reused, or is partly
    // used (once full, free_in_buffer counts the room left in spill)
    const bool tooLarge =
        dest.full &&
        (dest.spillWrapped || (dest.base.free_in_buffer < sizeof(dest.spill)));
    const size_t written =
        dest.full ? dest.capacity : (dest.capacity - dest.base.free_in_buffer);
    jpeg_destroy_compress(&cinfo);
    if (tooLarge) {
      return Status::TOO_LARGE;
    }
    size = static_cast<FwSizeType>(written);
    return Status::OK;
  }

  std::unique_ptr<libcamera::CameraManager> m_manager;
  std::shared_ptr<libcamera::Camera> m_camera;
  std::unique_ptr<libcamera::CameraConfiguration> m_config;
  std::unique_ptr<libcamera::FrameBufferAllocator> m_allocator;
  std::vector<std::unique_ptr<libcamera::Request>> m_requests;
  libcamera::Stream *m_stream;
  bool m_started;
  CameraSettings m_settings; //!< Settings of the last configure
  unsigned int m_width;
  unsigned int m_height;
  unsigned int m_stride;

  Os::Mutex m_mutex;     //!< Guards the members below
  unsigned int m_frames; //!< Frames discarded since start
  unsigned int
      m_settle; //!< Frames to discard before one is kept; NO_SETTLE keeps none
  libcamera::FrameBuffer *m_kept; //!< The kept frame
  bool m_keptError;               //!< The kept frame is in error or incomplete
  FrameInfo m_keptInfo;           //!< Exposure and gain of the kept frame
  int m_queueError = 0; //!< Code of a request the camera did not take back
};

} // namespace

Camera &getCamera() {
  static LibcameraCamera camera;
  return camera;
}

} // namespace RpiCamera
