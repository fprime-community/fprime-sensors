// ======================================================================
// \title  RpiCameraManagerTester.hpp
// \brief  hpp file for RpiCameraManager test harness implementation class
// ======================================================================

#ifndef RpiCamera_RpiCameraManagerTester_HPP
#define RpiCamera_RpiCameraManagerTester_HPP

#include <string>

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
    void testFileOpenFailure();
    void testFileWriteFailure();
    void testEmptyImage();
    void testOverwrite();
    void testBusyDuringCapture();

    //! RPICAM-010, 011: a queue with no room refuses the capture and does not stay busy
    void testQueueFull();

    void testRecoveryAfterFailure();
    void testRepeatedCaptures();
    void testTelemetry();
    void testPing();
    void testRandomSequences();

    //! One randomly chosen capture: nominal, camera failure, invalid setting or file failure
    struct RandomCapture : public STest::Rule<RpiCameraManagerTester> {
        RandomCapture() : STest::Rule<RpiCameraManagerTester>("RandomCapture") {}
        bool precondition(const RpiCameraManagerTester& state) override;
        void action(RpiCameraManagerTester& state) override;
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
    //! Path of a file in the test directory
    std::string path(const char* name) const;

    // Helpers: stimulus
    //! Send TAKE_IMAGE and run the component thread until its queue is empty
    void takeImage(const char* fileName);
    void dispatchAll();

    // Helpers: checks
    void assertSuccess(const char* fileName, U32 width, U32 height);
    void assertFailure(FailReason reason, FailStep step, I32 code, bool cameraUsed = true);
    //! takeImage() and assertFailure(), then a capture with the nominal set-up that succeeds
    void captureFails(const char* fileName, FailReason reason, FailStep step, I32 code, bool cameraUsed = true);
    void assertCameraClosed();
    //! The file holds exactly size bytes of the substitute's fill
    void assertFileContent(const char* fileName, FwSizeType size);
    static bool fileExists(const char* fileName);

    U32 m_cmdSeq;             //!< Sequence number of the last command
    U32 m_expectedCaptured;   //!< Shadow of ImagesCaptured
    U32 m_expectedFailed;     //!< Shadow of CaptureFailures
    std::string m_directory;  //!< Directory the tests write images to
    FakeCamera m_camera;
    RpiCameraManager component;
};

}  // namespace RpiCamera

#endif
