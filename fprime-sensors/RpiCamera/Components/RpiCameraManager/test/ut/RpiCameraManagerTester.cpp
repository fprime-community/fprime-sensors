// ======================================================================
// \title  RpiCameraManagerTester.cpp
// \brief  cpp file for RpiCameraManager test harness implementation class
// ======================================================================

#include "fprime-sensors/RpiCamera/Components/RpiCameraManager/test/ut/RpiCameraManagerTester.hpp"

#include <sys/stat.h>
#include <unistd.h>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <limits>

#include "Os/File.hpp"
#include "STest/Random/Random.hpp"

namespace RpiCamera {

// ----------------------------------------------------------------------
// Construction and destruction
// ----------------------------------------------------------------------

RpiCameraManagerTester::RpiCameraManagerTester()
    : RpiCameraManagerGTestBase("RpiCameraManagerTester", RpiCameraManagerTester::MAX_HISTORY_SIZE),
      m_cmdSeq(0),
      m_expectedCaptured(0),
      m_expectedFailed(0),
      component("RpiCameraManager") {
    // Short: a command string argument holds FW_CMD_STRING_MAX_SIZE (40 by default) characters
    char directory[] = "/tmp/RpiCam.XXXXXX";
    const char* const made = ::mkdtemp(directory);
    EXPECT_NE(made, nullptr);
    this->m_directory = directory;
    this->initComponents();
    this->connectPorts();
    this->component.configure(this->m_camera);
    this->setNominal();
    // What the component thread does when it starts
    this->component.preamble();
    this->clearHistory();
}

RpiCameraManagerTester::~RpiCameraManagerTester() {
    this->component.deinit();
    // Only files the tests name are in the directory; system() is fine in a test fixture
    const std::string command = "rm -rf '" + this->m_directory + "'";
    EXPECT_EQ(::system(command.c_str()), 0);
}

// ----------------------------------------------------------------------
// Helpers
// ----------------------------------------------------------------------

void RpiCameraManagerTester::setNominal() {
    this->m_camera.setNominal();
    this->paramSet_IMAGE_WIDTH(1920, Fw::ParamValid::VALID);
    this->paramSet_IMAGE_HEIGHT(1080, Fw::ParamValid::VALID);
    this->paramSet_JPEG_QUALITY(90, Fw::ParamValid::VALID);
    this->paramSet_EXPOSURE_TIME(0, Fw::ParamValid::VALID);
    this->paramSet_ANALOG_GAIN(0.0F, Fw::ParamValid::VALID);
    this->paramSet_BRIGHTNESS(0.0F, Fw::ParamValid::VALID);
    this->paramSet_CONTRAST(1.0F, Fw::ParamValid::VALID);
    this->paramSet_SATURATION(1.0F, Fw::ParamValid::VALID);
    this->paramSet_SHARPNESS(1.0F, Fw::ParamValid::VALID);
    this->paramSet_SETTLE_FRAMES(10, Fw::ParamValid::VALID);
    this->paramSet_FRAME_TIMEOUT(10000, Fw::ParamValid::VALID);
    this->loadParameters();
}

void RpiCameraManagerTester::loadParameters() {
    this->component.loadParameters();
}

std::string RpiCameraManagerTester::path(const char* name) const {
    return this->m_directory + "/" + name;
}

void RpiCameraManagerTester::dispatchAll() {
    while (this->component.m_queue.getMessagesAvailable() > 0) {
        ASSERT_EQ(this->component.doDispatch(), Fw::QueuedComponentBase::MSG_DISPATCH_OK);
    }
}

void RpiCameraManagerTester::takeImage(const char* fileName) {
    this->clearHistory();
    this->m_camera.clearLog();
    this->m_cmdSeq++;
    this->sendCmd_TAKE_IMAGE(TEST_INSTANCE_ID, this->m_cmdSeq, Fw::CmdStringArg(fileName));
    this->dispatchAll();
}

bool RpiCameraManagerTester::fileExists(const char* fileName) {
    struct stat info;
    return ::lstat(fileName, &info) == 0;
}

void RpiCameraManagerTester::assertCameraClosed() {
    ASSERT_GE(this->m_camera.logSize, 2U);
    ASSERT_EQ(this->m_camera.log[this->m_camera.logSize - 2], FakeCamera::STOP);
    ASSERT_EQ(this->m_camera.log[this->m_camera.logSize - 1], FakeCamera::CLOSE);
}

void RpiCameraManagerTester::assertFileContent(const char* fileName, FwSizeType size) {
    std::ifstream file(fileName, std::ios::binary);
    ASSERT_TRUE(file.good());
    FwSizeType count = 0;
    bool matches = true;
    char byte = 0;
    while (file.get(byte)) {
        matches = matches && (static_cast<U8>(byte) == this->m_camera.fill);
        count++;
    }
    ASSERT_EQ(count, size);
    ASSERT_TRUE(matches);
}

void RpiCameraManagerTester::assertSuccess(const char* fileName, U32 width, U32 height) {
    this->m_expectedCaptured++;
    const FwSizeType size = this->m_camera.imageSize;
    ASSERT_CMD_RESPONSE_SIZE(1);
    ASSERT_CMD_RESPONSE(0, RpiCameraManager::OPCODE_TAKE_IMAGE, this->m_cmdSeq, Fw::CmdResponse::OK);
    ASSERT_EVENTS_SIZE(2);
    ASSERT_EVENTS_CaptureStarted_SIZE(1);
    ASSERT_EVENTS_CaptureStarted(0, fileName);
    ASSERT_EVENTS_ImageCaptured_SIZE(1);
    ASSERT_EVENTS_ImageCaptured(0, fileName, width, height, size);
    ASSERT_TLM_SIZE(2);
    ASSERT_TLM_ImagesCaptured_SIZE(1);
    ASSERT_TLM_ImagesCaptured(0, this->m_expectedCaptured);
    ASSERT_TLM_LastImageSize_SIZE(1);
    ASSERT_TLM_LastImageSize(0, size);
    // The whole sequence, in order
    static const FakeCamera::Call SEQUENCE[] = {FakeCamera::DETECT, FakeCamera::OPEN,       FakeCamera::CONFIGURE,
                                                FakeCamera::START,  FakeCamera::WAIT_FRAME, FakeCamera::ENCODE,
                                                FakeCamera::STOP,   FakeCamera::CLOSE};
    ASSERT_EQ(this->m_camera.logSize, FW_NUM_ARRAY_ELEMENTS(SEQUENCE));
    for (U32 i = 0; i < FW_NUM_ARRAY_ELEMENTS(SEQUENCE); i++) {
        ASSERT_EQ(this->m_camera.log[i], SEQUENCE[i]) << "call " << i;
    }
    ASSERT_EQ(this->m_camera.settings.width, width);
    ASSERT_EQ(this->m_camera.settings.height, height);
    this->assertFileContent(fileName, size);
    ASSERT_FALSE(this->component.m_busy);
}

void RpiCameraManagerTester::assertFailure(FailReason reason, FailStep step, I32 code, bool cameraUsed) {
    this->m_expectedFailed++;
    ASSERT_CMD_RESPONSE_SIZE(1);
    ASSERT_CMD_RESPONSE(0, RpiCameraManager::OPCODE_TAKE_IMAGE, this->m_cmdSeq, Fw::CmdResponse::EXECUTION_ERROR);
    ASSERT_EVENTS_CaptureStarted_SIZE(1);
    ASSERT_EVENTS_CaptureFailed_SIZE(1);
    ASSERT_EVENTS_CaptureFailed(0, reason, step, code);
    ASSERT_EVENTS_ImageCaptured_SIZE(0);
    ASSERT_TLM_SIZE(1);
    ASSERT_TLM_CaptureFailures_SIZE(1);
    ASSERT_TLM_CaptureFailures(0, this->m_expectedFailed);
    if (cameraUsed) {
        this->assertCameraClosed();
    } else {
        ASSERT_EQ(this->m_camera.logSize, 0U);
    }
    ASSERT_FALSE(this->component.m_busy);
}

void RpiCameraManagerTester::captureFails(const char* fileName,
                                          FailReason reason,
                                          FailStep step,
                                          I32 code,
                                          bool cameraUsed) {
    const std::string good = this->path("after-failure.jpg");
    this->takeImage(fileName);
    this->assertFailure(reason, step, code, cameraUsed);
    ASSERT_FALSE(fileExists(fileName));
    // With the cause removed the next capture succeeds
    this->setNominal();
    this->takeImage(good.c_str());
    this->assertSuccess(good.c_str(), 1920, 1080);
}

// ----------------------------------------------------------------------
// Tests
// ----------------------------------------------------------------------

void RpiCameraManagerTester::testNominalCapture() {
    const std::string file = this->path("nominal.jpg");
    this->takeImage(file.c_str());
    this->assertSuccess(file.c_str(), 1920, 1080);
}

void RpiCameraManagerTester::testDefaultSettings() {
    // No parameter value is loaded: the component uses the defaults of the model
    const std::string file = this->path("defaults.jpg");
    this->takeImage(file.c_str());
    this->assertSuccess(file.c_str(), 1920, 1080);
    const CameraSettings& settings = this->m_camera.settings;
    ASSERT_EQ(settings.exposureTime, 0U);
    ASSERT_EQ(settings.analogGain, 0.0F);
    ASSERT_EQ(settings.brightness, 0.0F);
    ASSERT_EQ(settings.contrast, 1.0F);
    ASSERT_EQ(settings.saturation, 1.0F);
    ASSERT_EQ(settings.sharpness, 1.0F);
    ASSERT_EQ(this->m_camera.quality, 90U);
    ASSERT_EQ(this->m_camera.settleFrames, 10U);
    ASSERT_EQ(this->m_camera.frameTimeout, 10000U);
}

void RpiCameraManagerTester::testSettingsApplied() {
    const std::string file = this->path("settings.jpg");
    this->paramSet_IMAGE_WIDTH(4608, Fw::ParamValid::VALID);
    this->paramSet_IMAGE_HEIGHT(2592, Fw::ParamValid::VALID);
    this->paramSet_JPEG_QUALITY(55, Fw::ParamValid::VALID);
    this->paramSet_EXPOSURE_TIME(20000, Fw::ParamValid::VALID);
    this->paramSet_ANALOG_GAIN(2.5F, Fw::ParamValid::VALID);
    this->paramSet_BRIGHTNESS(-0.25F, Fw::ParamValid::VALID);
    this->paramSet_CONTRAST(1.5F, Fw::ParamValid::VALID);
    this->paramSet_SATURATION(0.5F, Fw::ParamValid::VALID);
    this->paramSet_SHARPNESS(2.0F, Fw::ParamValid::VALID);
    this->paramSet_SETTLE_FRAMES(3, Fw::ParamValid::VALID);
    this->paramSet_FRAME_TIMEOUT(2500, Fw::ParamValid::VALID);
    this->loadParameters();
    this->takeImage(file.c_str());
    this->assertSuccess(file.c_str(), 4608, 2592);
    const CameraSettings& settings = this->m_camera.settings;
    ASSERT_EQ(settings.exposureTime, 20000U);
    ASSERT_EQ(settings.analogGain, 2.5F);
    ASSERT_EQ(settings.brightness, -0.25F);
    ASSERT_EQ(settings.contrast, 1.5F);
    ASSERT_EQ(settings.saturation, 0.5F);
    ASSERT_EQ(settings.sharpness, 2.0F);
    ASSERT_EQ(this->m_camera.quality, 55U);
    ASSERT_EQ(this->m_camera.settleFrames, 3U);
    ASSERT_EQ(this->m_camera.frameTimeout, 2500U);

    // A parameter set by command while running applies to the next capture
    this->clearHistory();
    this->paramSet_JPEG_QUALITY(12, Fw::ParamValid::VALID);
    this->paramSend_JPEG_QUALITY(TEST_INSTANCE_ID, 1);
    ASSERT_CMD_RESPONSE_SIZE(1);
    ASSERT_CMD_RESPONSE(0, RpiCameraManager::OPCODE_JPEG_QUALITY_SET, 1, Fw::CmdResponse::OK);
    this->takeImage(file.c_str());
    this->assertSuccess(file.c_str(), 4608, 2592);
    ASSERT_EQ(this->m_camera.quality, 12U);
}

void RpiCameraManagerTester::testInvalidSettings() {
    const std::string file = this->path("invalid.jpg");
    const F32 nan = std::numeric_limits<F32>::quiet_NaN();
    const F32 infinity = std::numeric_limits<F32>::infinity();
    struct Case {
        Setting::T setting;
        std::function<void()> set;
    };
    const Case cases[] = {
        {Setting::IMAGE_WIDTH, [this]() { this->paramSet_IMAGE_WIDTH(0, Fw::ParamValid::VALID); }},
        {Setting::IMAGE_WIDTH, [this]() { this->paramSet_IMAGE_WIDTH(1921, Fw::ParamValid::VALID); }},
        {Setting::IMAGE_WIDTH, [this]() { this->paramSet_IMAGE_WIDTH(65502, Fw::ParamValid::VALID); }},
        {Setting::IMAGE_HEIGHT, [this]() { this->paramSet_IMAGE_HEIGHT(0, Fw::ParamValid::VALID); }},
        {Setting::IMAGE_HEIGHT, [this]() { this->paramSet_IMAGE_HEIGHT(1081, Fw::ParamValid::VALID); }},
        {Setting::IMAGE_HEIGHT, [this]() { this->paramSet_IMAGE_HEIGHT(0xFFFFFFFE, Fw::ParamValid::VALID); }},
        {Setting::JPEG_QUALITY, [this]() { this->paramSet_JPEG_QUALITY(0, Fw::ParamValid::VALID); }},
        {Setting::JPEG_QUALITY, [this]() { this->paramSet_JPEG_QUALITY(101, Fw::ParamValid::VALID); }},
        {Setting::EXPOSURE_TIME, [this]() { this->paramSet_EXPOSURE_TIME(0x80000000U, Fw::ParamValid::VALID); }},
        {Setting::ANALOG_GAIN, [this]() { this->paramSet_ANALOG_GAIN(0.5F, Fw::ParamValid::VALID); }},
        {Setting::ANALOG_GAIN, [this]() { this->paramSet_ANALOG_GAIN(-1.0F, Fw::ParamValid::VALID); }},
        {Setting::ANALOG_GAIN, [=]() { this->paramSet_ANALOG_GAIN(nan, Fw::ParamValid::VALID); }},
        {Setting::ANALOG_GAIN, [=]() { this->paramSet_ANALOG_GAIN(infinity, Fw::ParamValid::VALID); }},
        {Setting::BRIGHTNESS, [this]() { this->paramSet_BRIGHTNESS(1.01F, Fw::ParamValid::VALID); }},
        {Setting::BRIGHTNESS, [this]() { this->paramSet_BRIGHTNESS(-1.01F, Fw::ParamValid::VALID); }},
        {Setting::BRIGHTNESS, [=]() { this->paramSet_BRIGHTNESS(nan, Fw::ParamValid::VALID); }},
        {Setting::CONTRAST, [this]() { this->paramSet_CONTRAST(-0.01F, Fw::ParamValid::VALID); }},
        {Setting::CONTRAST, [this]() { this->paramSet_CONTRAST(32.5F, Fw::ParamValid::VALID); }},
        {Setting::CONTRAST, [=]() { this->paramSet_CONTRAST(nan, Fw::ParamValid::VALID); }},
        {Setting::SATURATION, [this]() { this->paramSet_SATURATION(-0.01F, Fw::ParamValid::VALID); }},
        {Setting::SATURATION, [this]() { this->paramSet_SATURATION(32.5F, Fw::ParamValid::VALID); }},
        {Setting::SATURATION, [=]() { this->paramSet_SATURATION(infinity, Fw::ParamValid::VALID); }},
        {Setting::SHARPNESS, [this]() { this->paramSet_SHARPNESS(-0.01F, Fw::ParamValid::VALID); }},
        {Setting::SHARPNESS, [this]() { this->paramSet_SHARPNESS(16.5F, Fw::ParamValid::VALID); }},
        {Setting::SHARPNESS, [=]() { this->paramSet_SHARPNESS(nan, Fw::ParamValid::VALID); }},
        {Setting::FRAME_TIMEOUT, [this]() { this->paramSet_FRAME_TIMEOUT(0, Fw::ParamValid::VALID); }},
        {Setting::FRAME_TIMEOUT, [this]() { this->paramSet_FRAME_TIMEOUT(60001, Fw::ParamValid::VALID); }},
    };
    for (const Case& testCase : cases) {
        SCOPED_TRACE(testCase.setting);
        this->setNominal();
        testCase.set();
        this->loadParameters();
        this->takeImage(file.c_str());
        // The camera is not touched and no file is made
        this->assertFailure(FailReason::INVALID_SETTING, FailStep::SETTINGS, 0, false);
        ASSERT_EVENTS_SIZE(3);
        ASSERT_EVENTS_InvalidSetting_SIZE(1);
        ASSERT_EVENTS_InvalidSetting(0, testCase.setting);
        ASSERT_FALSE(fileExists(file.c_str()));
    }

    // Every setting out of range is named, in the order of the enumeration
    this->setNominal();
    this->paramSet_JPEG_QUALITY(0, Fw::ParamValid::VALID);
    this->paramSet_IMAGE_HEIGHT(7, Fw::ParamValid::VALID);
    this->paramSet_SHARPNESS(99.0F, Fw::ParamValid::VALID);
    this->loadParameters();
    this->captureFails(file.c_str(), FailReason::INVALID_SETTING, FailStep::SETTINGS, 0, false);
}

void RpiCameraManagerTester::testSettingLimits() {
    // The ends of every range are accepted
    const std::string file = this->path("limits.jpg");
    this->paramSet_IMAGE_WIDTH(2, Fw::ParamValid::VALID);
    this->paramSet_IMAGE_HEIGHT(2, Fw::ParamValid::VALID);
    this->paramSet_JPEG_QUALITY(1, Fw::ParamValid::VALID);
    this->paramSet_EXPOSURE_TIME(1, Fw::ParamValid::VALID);
    this->paramSet_ANALOG_GAIN(1.0F, Fw::ParamValid::VALID);
    this->paramSet_BRIGHTNESS(-1.0F, Fw::ParamValid::VALID);
    this->paramSet_CONTRAST(0.0F, Fw::ParamValid::VALID);
    this->paramSet_SATURATION(0.0F, Fw::ParamValid::VALID);
    this->paramSet_SHARPNESS(0.0F, Fw::ParamValid::VALID);
    this->paramSet_SETTLE_FRAMES(0, Fw::ParamValid::VALID);
    this->paramSet_FRAME_TIMEOUT(1, Fw::ParamValid::VALID);
    this->loadParameters();
    this->takeImage(file.c_str());
    this->assertSuccess(file.c_str(), 2, 2);
    ASSERT_EQ(this->m_camera.quality, 1U);
    ASSERT_EQ(this->m_camera.settleFrames, 0U);
    ASSERT_EQ(this->m_camera.frameTimeout, 1U);

    this->paramSet_IMAGE_WIDTH(65500, Fw::ParamValid::VALID);
    this->paramSet_IMAGE_HEIGHT(65500, Fw::ParamValid::VALID);
    this->paramSet_JPEG_QUALITY(100, Fw::ParamValid::VALID);
    this->paramSet_EXPOSURE_TIME(0x7FFFFFFF, Fw::ParamValid::VALID);
    this->paramSet_ANALOG_GAIN(64.0F, Fw::ParamValid::VALID);
    this->paramSet_BRIGHTNESS(1.0F, Fw::ParamValid::VALID);
    this->paramSet_CONTRAST(32.0F, Fw::ParamValid::VALID);
    this->paramSet_SATURATION(32.0F, Fw::ParamValid::VALID);
    this->paramSet_SHARPNESS(16.0F, Fw::ParamValid::VALID);
    this->paramSet_SETTLE_FRAMES(0xFFFFFFFF, Fw::ParamValid::VALID);
    this->paramSet_FRAME_TIMEOUT(60000, Fw::ParamValid::VALID);
    this->loadParameters();
    this->takeImage(file.c_str());
    this->assertSuccess(file.c_str(), 65500, 65500);
    ASSERT_EQ(this->m_camera.settings.exposureTime, 0x7FFFFFFFU);
    ASSERT_EQ(this->m_camera.quality, 100U);
    ASSERT_EQ(this->m_camera.settleFrames, 0xFFFFFFFFU);
    ASSERT_EQ(this->m_camera.frameTimeout, 60000U);
}

void RpiCameraManagerTester::testNoCamera() {
    const std::string file = this->path("no-camera.jpg");
    this->m_camera.status[FakeCamera::DETECT] = Camera::Status::NO_CAMERA;
    this->takeImage(file.c_str());
    this->assertFailure(FailReason::NO_CAMERA, FailStep::DETECT, 0);
    // Nothing after detect is asked of the camera, which is still released
    ASSERT_EQ(this->m_camera.logSize, 3U);
    ASSERT_EQ(this->m_camera.log[0], FakeCamera::DETECT);
    ASSERT_FALSE(fileExists(file.c_str()));
    // The camera is attached again
    this->setNominal();
    this->takeImage(file.c_str());
    this->assertSuccess(file.c_str(), 1920, 1080);
}

void RpiCameraManagerTester::testCameraErrors() {
    const std::string file = this->path("camera-error.jpg");
    struct Case {
        FakeCamera::Call call;
        FailStep::T step;
        I32 code;
        U32 calls;  //!< Calls made, with the stop and close that end the capture
    };
    const Case cases[] = {
        {FakeCamera::DETECT, FailStep::DETECT, -5, 3},        {FakeCamera::OPEN, FailStep::OPEN, -16, 4},
        {FakeCamera::CONFIGURE, FailStep::CONFIGURE, -22, 5}, {FakeCamera::START, FailStep::START, -12, 6},
        {FakeCamera::WAIT_FRAME, FailStep::FRAME, -61, 7},    {FakeCamera::ENCODE, FailStep::ENCODE, 42, 8},
    };
    for (const Case& testCase : cases) {
        SCOPED_TRACE(testCase.call);
        this->setNominal();
        this->m_camera.status[testCase.call] = Camera::Status::ERROR;
        this->m_camera.code[testCase.call] = testCase.code;
        this->takeImage(file.c_str());
        this->assertFailure(FailReason::CAMERA_ERROR, testCase.step, testCase.code);
        ASSERT_EQ(this->m_camera.logSize, testCase.calls);
        ASSERT_EVENTS_SIZE(2);
        // An encode that fails leaves no file
        ASSERT_FALSE(fileExists(file.c_str()));
    }
}

void RpiCameraManagerTester::testFrameTimeout() {
    const std::string file = this->path("timeout.jpg");
    this->m_camera.status[FakeCamera::WAIT_FRAME] = Camera::Status::TIMEOUT;
    this->captureFails(file.c_str(), FailReason::TIMEOUT, FailStep::FRAME, 0);
}

void RpiCameraManagerTester::testFileOpenFailure() {
    const std::string file = this->path("nodir/a.jpg");
    this->takeImage(file.c_str());
    this->assertFailure(FailReason::FILE_ERROR, FailStep::FILE_OPEN, Os::File::DOESNT_EXIST);
    // The frame was taken, the encoder was not run
    ASSERT_EQ(this->m_camera.logSize, 7U);
    ASSERT_EQ(this->m_camera.log[4], FakeCamera::WAIT_FRAME);

    // A directory is not a file
    this->takeImage(this->m_directory.c_str());
    this->assertFailure(FailReason::FILE_ERROR, FailStep::FILE_OPEN, this->eventHistory_CaptureFailed->at(0).code);
    ASSERT_NE(this->eventHistory_CaptureFailed->at(0).code, static_cast<I32>(Os::File::OP_OK));
    ASSERT_TRUE(fileExists(this->m_directory.c_str()));

    // An empty name
    this->captureFails("", FailReason::FILE_ERROR, FailStep::FILE_OPEN, Os::File::DOESNT_EXIST);
}

void RpiCameraManagerTester::testFileWriteFailure() {
    // A link to /dev/full: the file opens, every write fails for want of space
    const std::string file = this->path("full.jpg");
    ASSERT_EQ(::symlink("/dev/full", file.c_str()), 0);
    this->takeImage(file.c_str());
    this->assertFailure(FailReason::FILE_ERROR, FailStep::FILE_WRITE, Os::File::NO_SPACE);
    ASSERT_EQ(this->m_camera.logSize, 8U);
    // The partial file (here the link) is removed
    ASSERT_FALSE(fileExists(file.c_str()));
    this->takeImage(file.c_str());
    this->assertSuccess(file.c_str(), 1920, 1080);
}

void RpiCameraManagerTester::testEmptyImage() {
    const std::string file = this->path("empty.jpg");
    this->m_camera.imageSize = 0;
    this->captureFails(file.c_str(), FailReason::CAMERA_ERROR, FailStep::ENCODE, 0);
}

void RpiCameraManagerTester::testOverwrite() {
    const std::string file = this->path("again.jpg");
    this->m_camera.imageSize = 100000;
    this->takeImage(file.c_str());
    this->assertSuccess(file.c_str(), 1920, 1080);
    // A smaller image replaces the file: nothing of the larger one is left
    this->m_camera.imageSize = 777;
    this->m_camera.fill = 0x3C;
    this->takeImage(file.c_str());
    this->assertSuccess(file.c_str(), 1920, 1080);
}

void RpiCameraManagerTester::testBusyDuringCapture() {
    const std::string first = this->path("first.jpg");
    const std::string second = this->path("second.jpg");
    U32 busyResponses = 0;
    // A second command arrives while the first capture waits for its frame
    this->m_camera.onWaitFrame = [this, &second, &busyResponses]() {
        ASSERT_TRUE(this->component.m_busy);
        this->sendCmd_TAKE_IMAGE(TEST_INSTANCE_ID, 999, Fw::CmdStringArg(second.c_str()));
        ASSERT_CMD_RESPONSE_SIZE(1);
        ASSERT_CMD_RESPONSE(0, RpiCameraManager::OPCODE_TAKE_IMAGE, 999, Fw::CmdResponse::EXECUTION_ERROR);
        ASSERT_EVENTS_CaptureFailed_SIZE(1);
        ASSERT_EVENTS_CaptureFailed(0, FailReason::BUSY, FailStep::RECEIVE, 0);
        ASSERT_TLM_CaptureFailures_SIZE(1);
        ASSERT_TLM_CaptureFailures(0, 1);
        // Nothing was queued for the refused command
        ASSERT_EQ(this->component.m_queue.getMessagesAvailable(), 0U);
        busyResponses++;
    };
    this->takeImage(first.c_str());
    ASSERT_EQ(busyResponses, 1U);
    // The first capture is not disturbed
    ASSERT_CMD_RESPONSE_SIZE(2);
    ASSERT_CMD_RESPONSE(1, RpiCameraManager::OPCODE_TAKE_IMAGE, this->m_cmdSeq, Fw::CmdResponse::OK);
    ASSERT_EVENTS_CaptureStarted_SIZE(1);
    ASSERT_EVENTS_ImageCaptured_SIZE(1);
    ASSERT_EVENTS_ImageCaptured(0, first.c_str(), 1920, 1080, this->m_camera.imageSize);
    ASSERT_EQ(this->m_camera.logSize, 8U);
    this->assertFileContent(first.c_str(), this->m_camera.imageSize);
    ASSERT_FALSE(fileExists(second.c_str()));
    ASSERT_FALSE(this->component.m_busy);
    this->m_expectedCaptured++;
    this->m_expectedFailed++;
    // Afterwards a command is accepted again
    this->setNominal();
    this->takeImage(second.c_str());
    this->assertSuccess(second.c_str(), 1920, 1080);
}

void RpiCameraManagerTester::testQueueFull() {
    const std::string file = this->path("full.jpg");
    const FwSizeType depth = TEST_INSTANCE_QUEUE_DEPTH;
    // Pings fill the queue: there is no room for the capture
    for (FwSizeType i = 0; i < depth; i++) {
        this->invoke_to_pingIn(0, static_cast<U32>(i));
    }
    ASSERT_EQ(this->component.m_queue.getMessagesAvailable(), depth);
    this->m_cmdSeq++;
    this->sendCmd_TAKE_IMAGE(TEST_INSTANCE_ID, this->m_cmdSeq, Fw::CmdStringArg(file.c_str()));
    ASSERT_CMD_RESPONSE_SIZE(1);
    ASSERT_CMD_RESPONSE(0, RpiCameraManager::OPCODE_TAKE_IMAGE, this->m_cmdSeq, Fw::CmdResponse::EXECUTION_ERROR);
    ASSERT_EVENTS_CaptureStarted_SIZE(0);
    ASSERT_EVENTS_CaptureFailed_SIZE(1);
    ASSERT_EVENTS_CaptureFailed(0, FailReason::BUSY, FailStep::RECEIVE, 0);
    ASSERT_TLM_CaptureFailures_SIZE(1);
    ASSERT_TLM_CaptureFailures(0, 1);
    ASSERT_EQ(this->m_camera.logSize, 0U);
    ASSERT_FALSE(fileExists(file.c_str()));
    // The refused command does not leave the component busy
    ASSERT_FALSE(this->component.m_busy);
    this->m_expectedFailed++;
    this->dispatchAll();
    ASSERT_from_pingOut_SIZE(depth);
    this->setNominal();
    this->takeImage(file.c_str());
    this->assertSuccess(file.c_str(), 1920, 1080);
}

void RpiCameraManagerTester::testRecoveryAfterFailure() {
    const std::string file = this->path("recovery.jpg");
    for (U32 call = FakeCamera::DETECT; call <= FakeCamera::ENCODE; call++) {
        SCOPED_TRACE(call);
        this->m_camera.status[call] = Camera::Status::ERROR;
        this->m_camera.code[call] = -1;
        this->takeImage(file.c_str());
        ASSERT_EVENTS_CaptureFailed_SIZE(1);
        ASSERT_FALSE(this->component.m_busy);
        this->m_expectedFailed++;
        this->setNominal();
        this->takeImage(file.c_str());
        this->assertSuccess(file.c_str(), 1920, 1080);
    }
}

void RpiCameraManagerTester::testRepeatedCaptures() {
    for (U32 i = 0; i < 50; i++) {
        const std::string file = this->path(("repeat-" + std::to_string(i) + ".jpg").c_str());
        this->m_camera.imageSize = 1000 + i;
        this->takeImage(file.c_str());
        this->assertSuccess(file.c_str(), 1920, 1080);
    }
    ASSERT_EQ(this->component.m_captured, 50U);
    ASSERT_EQ(this->component.m_failed, 0U);
}

void RpiCameraManagerTester::testTelemetry() {
    // At start every channel is published once
    this->clearHistory();
    this->component.preamble();
    ASSERT_TLM_SIZE(3);
    ASSERT_TLM_ImagesCaptured(0, 0);
    ASSERT_TLM_CaptureFailures(0, 0);
    ASSERT_TLM_LastImageSize(0, 0);
    // Afterwards only what changed (checked by assertSuccess and assertFailure)
    const std::string file = this->path("telemetry.jpg");
    this->takeImage(file.c_str());
    this->assertSuccess(file.c_str(), 1920, 1080);
    this->m_camera.status[FakeCamera::START] = Camera::Status::ERROR;
    this->takeImage(file.c_str());
    this->assertFailure(FailReason::CAMERA_ERROR, FailStep::START, 0);
    ASSERT_TLM_LastImageSize_SIZE(0);
    ASSERT_TLM_ImagesCaptured_SIZE(0);
}

void RpiCameraManagerTester::testPing() {
    this->invoke_to_pingIn(0, 0xC0FFEE);
    this->dispatchAll();
    ASSERT_from_pingOut_SIZE(1);
    ASSERT_from_pingOut(0, 0xC0FFEE);
}

bool RpiCameraManagerTester::RandomCapture::precondition(const RpiCameraManagerTester& state) {
    return !state.component.m_busy;
}

void RpiCameraManagerTester::RandomCapture::action(RpiCameraManagerTester& state) {
    const std::string file = state.path("random.jpg");
    state.setNominal();
    const U32 choice = STest::Random::lowerUpper(0, 9);
    if (choice <= 4) {
        state.m_camera.imageSize = STest::Random::lowerUpper(1, 200000);
        state.m_camera.fill = static_cast<U8>(STest::Random::lowerUpper(0, 255));
        state.takeImage(file.c_str());
        state.assertSuccess(file.c_str(), 1920, 1080);
    } else if (choice <= 6) {
        const U32 call = STest::Random::lowerUpper(FakeCamera::DETECT, FakeCamera::ENCODE);
        static const FailStep::T STEPS[] = {FailStep::DETECT, FailStep::OPEN,  FailStep::CONFIGURE,
                                            FailStep::START,  FailStep::FRAME, FailStep::ENCODE};
        const I32 code = -static_cast<I32>(STest::Random::lowerUpper(1, 200));
        state.m_camera.status[call] = Camera::Status::ERROR;
        state.m_camera.code[call] = code;
        state.takeImage(file.c_str());
        state.assertFailure(FailReason::CAMERA_ERROR, STEPS[call], code);
    } else if (choice == 7) {
        state.paramSet_JPEG_QUALITY(static_cast<U8>(STest::Random::lowerUpper(101, 255)), Fw::ParamValid::VALID);
        state.loadParameters();
        state.takeImage(file.c_str());
        state.assertFailure(FailReason::INVALID_SETTING, FailStep::SETTINGS, 0, false);
    } else {
        const std::string missing = state.path("nodir/r.jpg");
        state.takeImage(missing.c_str());
        state.assertFailure(FailReason::FILE_ERROR, FailStep::FILE_OPEN, Os::File::DOESNT_EXIST);
    }
    ASSERT_EQ(state.component.m_captured, state.m_expectedCaptured);
    ASSERT_EQ(state.component.m_failed, state.m_expectedFailed);
}

void RpiCameraManagerTester::testRandomSequences() {
    RandomCapture rule;
    for (U32 i = 0; i < 500; i++) {
        ASSERT_TRUE(rule.precondition(*this));
        rule.apply(*this);
        if (::testing::Test::HasFatalFailure()) {
            return;
        }
    }
}

}  // namespace RpiCamera
