// ======================================================================
// \title  RpiCameraManager.hpp
// \brief  hpp file for RpiCameraManager component implementation class
// ======================================================================

#ifndef RpiCamera_RpiCameraManager_HPP
#define RpiCamera_RpiCameraManager_HPP

#include "fprime-sensors/RpiCamera/Components/RpiCameraManager/Camera.hpp"
#include "fprime-sensors/RpiCamera/Components/RpiCameraManager/RpiCameraManagerComponentAc.hpp"

namespace RpiCamera {

class RpiCameraManager final : public RpiCameraManagerComponentBase {
  friend class RpiCameraManagerTester;

public:
  // ----------------------------------------------------------------------
  // Component construction and destruction
  // ----------------------------------------------------------------------

  //! Construct RpiCameraManager object
  explicit RpiCameraManager(const char *const compName //!< The component name
  );

  //! Destroy RpiCameraManager object
  ~RpiCameraManager();

  RpiCameraManager(const RpiCameraManager &) = delete;
  RpiCameraManager &operator=(const RpiCameraManager &) = delete;

  //! Set the camera. Called once before the component thread starts.
  void configure(
      Camera &camera //!< The camera interface, e.g. RpiCamera::getCamera()
  );

private:
  //! Result of one step of a capture
  struct StepResult {
    bool ok;
    FailReason reason;
    FailStep step;
    I32 code;
  };

  //! What one capture reads from the parameters
  struct CaptureSettings {
    CameraSettings camera;
    U8 quality;
    U32 settleFrames;
    U32 frameTimeout;
    U32 imageSizeLimit;
  };

  //! Publish the channels when the component thread starts
  void preamble() override;

  //! Handler implementation for pingIn
  void pingIn_handler(FwIndexType portNum, //!< The port number
                      U32 key              //!< Value to return to pinger
                      ) override;

  //! Handler implementation for command TAKE_IMAGE
  void TAKE_IMAGE_cmdHandler(FwOpcodeType opCode, //!< The opcode
                             U32 cmdSeq //!< The command sequence number
                             ) override;

  //! Handler implementation for capture
  void capture_internalInterfaceHandler(
      FwOpcodeType opCode, //!< Opcode of the command
      U32 cmdSeq           //!< Sequence number of the command
      ) override;

  //! Refuse a TAKE_IMAGE with reason BUSY. The component guard is held.
  void refuse(FwOpcodeType opCode, U32 cmdSeq);

  //! Step SETTINGS: read the parameters and check their ranges
  StepResult readSettings(CaptureSettings &settings);

  //! Steps DETECT to FRAME
  StepResult acquireFrame(const CaptureSettings &settings, FrameInfo &frame);

  //! Steps CONTAINER and ENCODE: obtain a container, encode the JPEG into it
  //! and complete its records. The buffer of a container that was obtained and
  //! is not sent (no room for an image, or ENCODE failed) is returned.
  StepResult fillContainer(const CaptureSettings &settings,
                           const FrameInfo &frame, DpContainer &container,
                           FwSizeType &size);

  //! Count the result, publish the changed channels and clear the busy flag
  void endCapture(bool captured, FwSizeType size);

  //! Map a camera status to a step result
  static StepResult cameraResult(Camera::Status status, FailStep step,
                                 I32 code);

  //! A failed step
  static StepResult failure(FailReason reason, FailStep step, I32 code);

  //! A step that succeeded
  static StepResult success();

  Camera *m_camera; //!< The camera interface
  bool m_busy;      //!< A capture is accepted and has not ended
  U32 m_captured;   //!< Images captured and sent
  U32 m_failed;     //!< TAKE_IMAGE commands that failed
};

} // namespace RpiCamera

#endif
