// ======================================================================
// \title  Camera.hpp
// \brief  Camera interface of RpiCameraManager
// ======================================================================

#ifndef RpiCamera_Camera_HPP
#define RpiCamera_Camera_HPP

#include "Fw/FPrimeBasicTypes.hpp"
#include "Fw/Types/SuccessEnumAc.hpp"

namespace RpiCamera {

//! Receives the bytes of an encoded image, in order
class ImageSink {
  public:
    virtual ~ImageSink() = default;

    //! Take the next bytes of the image. After a FAILURE no more bytes are offered.
    virtual Fw::Success write(const U8* data,  //!< The bytes
                              FwSizeType size  //!< Number of bytes
                              ) = 0;
};

//! What a capture asks of the camera
struct CameraSettings {
    U32 width;         //!< Image width in pixels
    U32 height;        //!< Image height in pixels
    U32 exposureTime;  //!< Exposure time in microseconds; 0: chosen by the camera
    F32 analogGain;    //!< Analog gain; 0: chosen by the camera
    F32 brightness;    //!< -1.0 to 1.0
    F32 contrast;      //!< 1.0: unchanged
    F32 saturation;    //!< 1.0: unchanged
    F32 sharpness;     //!< 1.0: normal
};

//! One camera. A capture calls, in order: detect, open, configure, start,
//! waitFrame, encode, stop, close. The frame kept by waitFrame stays inside
//! the object until stop.
class Camera {
  public:
    enum class Status : U8 {
        OK,          //!< The call succeeded
        NO_CAMERA,   //!< The camera library lists no camera
        ERROR,       //!< A library call failed or the frame is in error or incomplete
        TIMEOUT,     //!< No frame arrived within the limit
        SINK_ERROR,  //!< The image sink refused bytes
    };

    virtual ~Camera() = default;

    //! List the cameras
    virtual Status detect(I32& code  //!< Return code of the failing library call, else unchanged
                          ) = 0;

    //! Open the first camera
    virtual Status open(I32& code) = 0;

    //! Apply the settings: frames of width x height pixels, YUV420
    virtual Status configure(const CameraSettings& settings, I32& code) = 0;

    //! Start the stream
    virtual Status start(I32& code) = 0;

    //! Discard settleFrames frames and keep the next one. The wait is
    //! limited to timeoutMs on a monotonic clock.
    virtual Status waitFrame(U32 timeoutMs, U32 settleFrames, I32& code) = 0;

    //! Encode the kept frame as a JPEG and hand its bytes to the sink
    virtual Status encode(U8 quality,       //!< libjpeg quality, 1 to 100
                          ImageSink& sink,  //!< Receives the JPEG
                          I32& code) = 0;

    //! Stop the stream. Returns only after no frame callback can run.
    virtual void stop() = 0;

    //! Release the camera. Safe to call in any state.
    virtual void close() = 0;
};

//! The camera of this build: libcamera, or one that lists no camera when the
//! component was built without libcamera
Camera& getCamera();

}  // namespace RpiCamera

#endif
