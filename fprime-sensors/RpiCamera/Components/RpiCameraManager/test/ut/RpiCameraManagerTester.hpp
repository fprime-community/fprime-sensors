// ======================================================================
// \title  RpiCameraManagerTester.hpp
// \brief  hpp file for RpiCameraManager test harness implementation class
// ======================================================================

#ifndef RpiCamera_RpiCameraManagerTester_HPP
#define RpiCamera_RpiCameraManagerTester_HPP

#include <vector>

#include "STest/Rule/Rule.hpp"
#include "fprime-sensors/RpiCamera/Components/RpiCameraManager/RpiCameraManager.hpp"
#include "fprime-sensors/RpiCamera/Components/RpiCameraManager/RpiCameraManagerGTestBase.hpp"
#include "fprime-sensors/RpiCamera/Components/RpiCameraManager/test/ut/FakeCamera.hpp"

namespace RpiCamera {

class RpiCameraManagerTester final : public RpiCameraManagerGTestBase {
public:
  static const FwSizeType MAX_HISTORY_SIZE = 100;
  static const FwEnumStoreType TEST_INSTANCE_ID = 0;
  static const FwSizeType TEST_INSTANCE_QUEUE_DEPTH = 5;

  RpiCameraManagerTester();
  ~RpiCameraManagerTester();

  // Tests of SDD section 7
  void testNominalCapture();
  void testDefaultSettings();
  void testSettingsApplied();
  void testInvalidSettings();
  void testSettingLimits();
  void testNoCamera();
  void testCameraErrors();
  void testFrameTimeout();
  void testNoContainer();
  void testShortContainer();
  void testImageTooLarge();
  void testImageSizeLimit();
  void testEmptyImage();
  void testOversizedReport();
  void testContainerLayout();
  void testBusyDuringCapture();

  //! RPICAM-010, 011: a queue with no room refuses the capture and does not
  //! stay busy
  void testQueueFull();

  void testRecoveryAfterFailure();
  void testRepeatedCaptures();
  void testTelemetry();
  void testPing();
  void testRandomSequences();

  //! One randomly chosen capture: nominal, camera failure, invalid setting or
  //! container failure
  struct RandomCapture : public STest::Rule<RpiCameraManagerTester> {
    RandomCapture() : STest::Rule<RpiCameraManagerTester>("RandomCapture") {}
    bool precondition(const RpiCameraManagerTester &state) override;
    void action(RpiCameraManagerTester &state) override;
  };

private:
  // Generated helpers
  void connectPorts();
  void initComponents();

  // Helpers: set-up
  //! The parameters at their defaults, the camera nominal
  void setNominal();
  //! Give the component the current tester parameter values
  void loadParameters();
  //! Size of the buffer a capture with the current parameters requests
  FwSizeType requestSize(U32 width, U32 height);

  // Stand-in for DpManager and its buffer manager
  Fw::Success::T productGet_handler(FwDpIdType id, FwSizeType dataSize,
                                    Fw::Buffer &buffer) override;

  // Helpers: stimulus
  //! Send TAKE_IMAGE and run the component thread until its queue is empty
  void takeImage();
  void dispatchAll();

  // Helpers: checks
  //! The capture succeeded: one container was requested and sent, and it holds
  //! the image
  void assertSuccess(U32 width, U32 height);
  void assertFailure(FailReason reason, FailStep step, I32 code,
                     bool cameraUsed = true);
  //! takeImage() and assertFailure(), then a capture with the nominal set-up
  //! that succeeds
  void captureFails(FailReason reason, FailStep step, I32 code,
                    bool cameraUsed = true);
  void assertCameraClosed();
  //! No container was sent; one obtained was returned to the buffer manager
  void assertNothingSent(bool containerObtained);
  //! Nothing was written outside the buffer handed out
  void assertGuardsIntact() const;

  U32 m_cmdSeq;           //!< Sequence number of the last command
  U32 m_expectedCaptured; //!< Shadow of ImagesCaptured
  U32 m_expectedFailed;   //!< Shadow of CaptureFailures
  // Buffer manager stand-in
  std::vector<U8> m_storage; //!< Guard, buffer of the last request, guard
  bool m_noBuffer;           //!< The next request finds no buffer
  FwSizeType m_shortBy; //!< Bytes the next buffer is smaller than requested
  U32 m_outstanding;    //!< Buffers handed out since the last command
  FakeCamera m_camera;
  RpiCameraManager component;
};

} // namespace RpiCamera

#endif
