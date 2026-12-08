// ======================================================================
// \title  RpiCameraManagerTester.cpp
// \brief  cpp file for RpiCameraManager test harness implementation class
// ======================================================================

#include "fprime-sensors/RpiCamera/Components/RpiCameraManager/test/ut/RpiCameraManagerTester.hpp"

#include <cmath>
#include <limits>

#include "Fw/Dp/DpContainer.hpp"
#include "STest/Random/Random.hpp"

namespace RpiCamera {

namespace {
// What the component writes in front of the JPEG: the ImageInfoRecord record
// and the header of JpegRecord
constexpr FwSizeType INFO_RECORD_SIZE =
    sizeof(FwDpIdType) + ImageInfo::SERIALIZED_SIZE;
constexpr FwSizeType JPEG_OFFSET =
    INFO_RECORD_SIZE + sizeof(FwDpIdType) + sizeof(FwSizeStoreType);
//! Base id of the component under test: not 0, so that an id written without
//! it is seen
constexpr FwDpIdType ID_BASE = 0x1200;
constexpr FwDpIdType CONTAINER_ID = ID_BASE; //!< Image
constexpr FwDpPriorityType CONTAINER_PRIORITY = 10;
// Buffer manager stand-in
constexpr FwSizeType GUARD_SIZE =
    64; //!< Bytes around the buffer that must stay untouched
constexpr U8 GUARD_FILL = 0x5A;
constexpr U8 BUFFER_FILL =
    0xEE; //!< What the buffer holds when it is handed out
} // namespace

// ----------------------------------------------------------------------
// Construction and destruction
// ----------------------------------------------------------------------

RpiCameraManagerTester::RpiCameraManagerTester()
    : RpiCameraManagerGTestBase("RpiCameraManagerTester",
                                RpiCameraManagerTester::MAX_HISTORY_SIZE),
      m_cmdSeq(0), m_expectedCaptured(0), m_expectedFailed(0),
      m_noBuffer(false), m_shortBy(0), m_outstanding(0),
      component("RpiCameraManager") {
  this->initComponents();
  this->connectPorts();
  this->setIdBase(ID_BASE);
  this->component.setIdBase(ID_BASE);
  this->component.configure(this->m_camera);
  this->setNominal();
  this->setTestTime(Fw::Time(TimeBase::TB_WORKSTATION_TIME, 1234, 567));
  // What the component thread does when it starts
  this->component.preamble();
  this->clearHistory();
}

RpiCameraManagerTester::~RpiCameraManagerTester() { this->component.deinit(); }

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
  this->paramSet_IMAGE_SIZE_LIMIT(0, Fw::ParamValid::VALID);
  this->loadParameters();
  this->m_noBuffer = false;
  this->m_shortBy = 0;
}

void RpiCameraManagerTester::loadParameters() {
  this->component.loadParameters();
}

FwSizeType RpiCameraManagerTester::requestSize(U32 width, U32 height) {
  Fw::ParamValid valid = Fw::ParamValid::INVALID;
  FwSizeType limit = this->component.paramGet_IMAGE_SIZE_LIMIT(valid);
  if (limit == 0) {
    limit = (static_cast<FwSizeType>(width) * height) / 2 + 65536;
  }
  return Fw::DpContainer::getPacketSizeForDataSize(JPEG_OFFSET + limit);
}

Fw::Success::T RpiCameraManagerTester::productGet_handler(FwDpIdType id,
                                                          FwSizeType dataSize,
                                                          Fw::Buffer &buffer) {
  this->pushProductGetEntry(id, dataSize);
  if (this->m_noBuffer) {
    return Fw::Success::FAILURE;
  }
  FW_ASSERT(dataSize > this->m_shortBy);
  const FwSizeType size = dataSize - this->m_shortBy;
  this->m_storage.assign(static_cast<size_t>(size + 2 * GUARD_SIZE),
                         GUARD_FILL);
  for (FwSizeType i = 0; i < size; i++) {
    this->m_storage[static_cast<size_t>(GUARD_SIZE + i)] = BUFFER_FILL;
  }
  buffer.set(&this->m_storage[GUARD_SIZE], size, 0xCAFE);
  this->m_outstanding++;
  return Fw::Success::SUCCESS;
}

void RpiCameraManagerTester::dispatchAll() {
  while (this->component.m_queue.getMessagesAvailable() > 0) {
    ASSERT_EQ(this->component.doDispatch(),
              Fw::QueuedComponentBase::MSG_DISPATCH_OK);
  }
}

void RpiCameraManagerTester::takeImage() {
  this->clearHistory();
  this->m_camera.clearLog();
  this->m_outstanding = 0;
  this->m_cmdSeq++;
  this->sendCmd_TAKE_IMAGE(TEST_INSTANCE_ID, this->m_cmdSeq);
  this->dispatchAll();
}

void RpiCameraManagerTester::assertCameraClosed() {
  ASSERT_GE(this->m_camera.logSize, 2U);
  ASSERT_EQ(this->m_camera.log[this->m_camera.logSize - 2], FakeCamera::STOP);
  ASSERT_EQ(this->m_camera.log[this->m_camera.logSize - 1], FakeCamera::CLOSE);
}

void RpiCameraManagerTester::assertGuardsIntact() const {
  if (this->m_storage.empty()) {
    return;
  }
  const size_t size = this->m_storage.size();
  for (size_t i = 0; i < GUARD_SIZE; i++) {
    ASSERT_EQ(this->m_storage[i], GUARD_FILL)
        << "guard before the buffer, byte " << i;
    ASSERT_EQ(this->m_storage[size - 1 - i], GUARD_FILL)
        << "guard after the buffer, byte " << i;
  }
}

void RpiCameraManagerTester::assertNothingSent(bool containerObtained) {
  ASSERT_PRODUCT_SEND_SIZE(0);
  if (containerObtained) {
    // The buffer goes back exactly once, as it was handed out
    ASSERT_from_containerReturnOut_SIZE(1);
    const Fw::Buffer &returned =
        this->fromPortHistory_containerReturnOut->at(0).fwBuffer;
    ASSERT_EQ(returned.getData(), &this->m_storage[GUARD_SIZE]);
    ASSERT_EQ(returned.getSize(), this->m_storage.size() - 2 * GUARD_SIZE);
    ASSERT_EQ(returned.getContext(), 0xCAFEU);
  } else {
    ASSERT_from_containerReturnOut_SIZE(0);
  }
  this->assertGuardsIntact();
}

void RpiCameraManagerTester::assertSuccess(U32 width, U32 height) {
  this->m_expectedCaptured++;
  const FwSizeType size = this->m_camera.imageSize;
  ASSERT_CMD_RESPONSE_SIZE(1);
  ASSERT_CMD_RESPONSE(0, ID_BASE + RpiCameraManager::OPCODE_TAKE_IMAGE,
                      this->m_cmdSeq, Fw::CmdResponse::OK);
  ASSERT_EVENTS_SIZE(2);
  ASSERT_EVENTS_CaptureStarted_SIZE(1);
  ASSERT_EVENTS_ImageCaptured_SIZE(1);
  ASSERT_EVENTS_ImageCaptured(0, width, height, size);
  ASSERT_TLM_SIZE(2);
  ASSERT_TLM_ImagesCaptured_SIZE(1);
  ASSERT_TLM_ImagesCaptured(0, this->m_expectedCaptured);
  ASSERT_TLM_LastImageSize_SIZE(1);
  ASSERT_TLM_LastImageSize(0, size);
  // The whole sequence, in order
  static const FakeCamera::Call SEQUENCE[] = {
      FakeCamera::DETECT, FakeCamera::OPEN,       FakeCamera::CONFIGURE,
      FakeCamera::START,  FakeCamera::WAIT_FRAME, FakeCamera::ENCODE,
      FakeCamera::STOP,   FakeCamera::CLOSE};
  ASSERT_EQ(this->m_camera.logSize, FW_NUM_ARRAY_ELEMENTS(SEQUENCE));
  for (U32 i = 0; i < FW_NUM_ARRAY_ELEMENTS(SEQUENCE); i++) {
    ASSERT_EQ(this->m_camera.log[i], SEQUENCE[i]) << "call " << i;
  }
  ASSERT_EQ(this->m_camera.settings.width, width);
  ASSERT_EQ(this->m_camera.settings.height, height);

  // One container was requested, for the size limit of the image
  ASSERT_PRODUCT_GET_SIZE(1);
  ASSERT_PRODUCT_GET(0, CONTAINER_ID, this->requestSize(width, height));
  // The encoder was given the part of the container behind the record headers,
  // and no more
  const FwSizeType granted = this->m_storage.size() - 2 * GUARD_SIZE;
  ASSERT_EQ(this->m_camera.encodeData,
            &this->m_storage[GUARD_SIZE + Fw::DpContainer::DATA_OFFSET +
                             JPEG_OFFSET]);
  ASSERT_EQ(this->m_camera.encodeCapacity,
            granted - Fw::DpContainer::MIN_PACKET_SIZE - JPEG_OFFSET);

  // It was sent, not returned, and it decodes as the standard records
  ASSERT_from_containerReturnOut_SIZE(0);
  ASSERT_PRODUCT_SEND_SIZE(1);
  Fw::Buffer buffer;
  const Fw::DpContainer::Header::UserData userData = {};
  ASSERT_PRODUCT_SEND(0, CONTAINER_ID, CONTAINER_PRIORITY,
                      Fw::Time(TimeBase::TB_WORKSTATION_TIME, 1234, 567), 0,
                      userData, Fw::DpState::UNTRANSMITTED, JPEG_OFFSET + size,
                      buffer);
  // The buffer is the one handed out, cut to the packet
  ASSERT_EQ(buffer.getData(), &this->m_storage[GUARD_SIZE]);
  ASSERT_EQ(buffer.getSize(),
            Fw::DpContainer::getPacketSizeForDataSize(JPEG_OFFSET + size));
  ASSERT_EQ(buffer.getContext(), 0xCAFEU);
  Fw::ExternalSerializeBuffer deserializer(
      &buffer.getData()[Fw::DpContainer::DATA_OFFSET], JPEG_OFFSET);
  ASSERT_EQ(deserializer.setBuffLen(JPEG_OFFSET), Fw::FW_SERIALIZE_OK);
  FwDpIdType recordId = 0xFFFF;
  ASSERT_EQ(deserializer.deserializeTo(recordId), Fw::FW_SERIALIZE_OK);
  ASSERT_EQ(recordId,
            static_cast<FwDpIdType>(
                ID_BASE + RpiCameraManager::RecordId::ImageInfoRecord));
  ImageInfo info;
  ASSERT_EQ(deserializer.deserializeTo(info), Fw::FW_SERIALIZE_OK);
  ASSERT_EQ(info.get_width(), width);
  ASSERT_EQ(info.get_height(), height);
  ASSERT_EQ(info.get_quality(), this->m_camera.quality);
  // What the camera reports of the frame, not what was asked for
  ASSERT_EQ(info.get_exposureTime(), this->m_camera.frameInfo.exposureTime);
  ASSERT_EQ(info.get_analogGain(), this->m_camera.frameInfo.analogGain);
  ASSERT_EQ(deserializer.deserializeTo(recordId), Fw::FW_SERIALIZE_OK);
  ASSERT_EQ(recordId, static_cast<FwDpIdType>(
                          ID_BASE + RpiCameraManager::RecordId::JpegRecord));
  FwSizeType count = 0;
  ASSERT_EQ(deserializer.deserializeSize(count), Fw::FW_SERIALIZE_OK);
  ASSERT_EQ(count, size);
  ASSERT_EQ(deserializer.getDeserializeSizeLeft(), 0U);
  const U8 *const jpeg =
      &buffer.getData()[Fw::DpContainer::DATA_OFFSET + JPEG_OFFSET];
  bool matches = true;
  for (FwSizeType i = 0; i < size; i++) {
    matches = matches && (jpeg[i] == this->m_camera.fill);
  }
  ASSERT_TRUE(matches);
  // After the JPEG only the data hash is left in the packet
  ASSERT_EQ(buffer.getSize() - Fw::DpContainer::DATA_OFFSET - JPEG_OFFSET -
                size,
            HASH_DIGEST_LENGTH);
  this->assertGuardsIntact();
  ASSERT_EQ(this->m_outstanding, 1U);
  ASSERT_FALSE(this->component.m_busy);
}

void RpiCameraManagerTester::assertFailure(FailReason reason, FailStep step,
                                           I32 code, bool cameraUsed) {
  this->m_expectedFailed++;
  ASSERT_CMD_RESPONSE_SIZE(1);
  ASSERT_CMD_RESPONSE(0, ID_BASE + RpiCameraManager::OPCODE_TAKE_IMAGE,
                      this->m_cmdSeq, Fw::CmdResponse::EXECUTION_ERROR);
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
  // No product is sent, and a container that was obtained is returned
  ASSERT_LE(this->m_outstanding, 1U);
  this->assertNothingSent(this->m_outstanding == 1);
  ASSERT_FALSE(this->component.m_busy);
}

void RpiCameraManagerTester::captureFails(FailReason reason, FailStep step,
                                          I32 code, bool cameraUsed) {
  this->takeImage();
  this->assertFailure(reason, step, code, cameraUsed);
  // With the cause removed the next capture succeeds
  this->setNominal();
  this->takeImage();
  this->assertSuccess(1920, 1080);
}

// ----------------------------------------------------------------------
// Tests
// ----------------------------------------------------------------------

void RpiCameraManagerTester::testNominalCapture() {
  this->takeImage();
  this->assertSuccess(1920, 1080);
}

void RpiCameraManagerTester::testDefaultSettings() {
  // The parameter database has no value: the component uses the defaults of
  // the model
  this->paramSet_IMAGE_WIDTH(2, Fw::ParamValid::INVALID);
  this->paramSet_IMAGE_HEIGHT(2, Fw::ParamValid::INVALID);
  this->paramSet_JPEG_QUALITY(1, Fw::ParamValid::INVALID);
  this->paramSet_EXPOSURE_TIME(1, Fw::ParamValid::INVALID);
  this->paramSet_ANALOG_GAIN(9.0F, Fw::ParamValid::INVALID);
  this->paramSet_BRIGHTNESS(0.5F, Fw::ParamValid::INVALID);
  this->paramSet_CONTRAST(9.0F, Fw::ParamValid::INVALID);
  this->paramSet_SATURATION(9.0F, Fw::ParamValid::INVALID);
  this->paramSet_SHARPNESS(9.0F, Fw::ParamValid::INVALID);
  this->paramSet_SETTLE_FRAMES(1, Fw::ParamValid::INVALID);
  this->paramSet_FRAME_TIMEOUT(1, Fw::ParamValid::INVALID);
  this->paramSet_IMAGE_SIZE_LIMIT(2048, Fw::ParamValid::INVALID);
  this->loadParameters();
  this->takeImage();
  this->assertSuccess(1920, 1080);
  const CameraSettings &settings = this->m_camera.settings;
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
  this->takeImage();
  this->assertSuccess(4608, 2592);
  const CameraSettings &settings = this->m_camera.settings;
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
  ASSERT_CMD_RESPONSE(0, ID_BASE + RpiCameraManager::OPCODE_JPEG_QUALITY_SET, 1,
                      Fw::CmdResponse::OK);
  this->takeImage();
  this->assertSuccess(4608, 2592);
  ASSERT_EQ(this->m_camera.quality, 12U);
}

void RpiCameraManagerTester::testInvalidSettings() {
  const F32 nan = std::numeric_limits<F32>::quiet_NaN();
  const F32 infinity = std::numeric_limits<F32>::infinity();
  struct Case {
    Setting::T setting;
    std::function<void()> set;
  };
  const Case cases[] = {
      {Setting::IMAGE_WIDTH,
       [this]() { this->paramSet_IMAGE_WIDTH(0, Fw::ParamValid::VALID); }},
      {Setting::IMAGE_WIDTH,
       [this]() { this->paramSet_IMAGE_WIDTH(1921, Fw::ParamValid::VALID); }},
      {Setting::IMAGE_WIDTH,
       [this]() { this->paramSet_IMAGE_WIDTH(65502, Fw::ParamValid::VALID); }},
      {Setting::IMAGE_HEIGHT,
       [this]() { this->paramSet_IMAGE_HEIGHT(0, Fw::ParamValid::VALID); }},
      {Setting::IMAGE_HEIGHT,
       [this]() { this->paramSet_IMAGE_HEIGHT(1081, Fw::ParamValid::VALID); }},
      {Setting::IMAGE_HEIGHT,
       [this]() {
         this->paramSet_IMAGE_HEIGHT(0xFFFFFFFE, Fw::ParamValid::VALID);
       }},
      {Setting::JPEG_QUALITY,
       [this]() { this->paramSet_JPEG_QUALITY(0, Fw::ParamValid::VALID); }},
      {Setting::JPEG_QUALITY,
       [this]() { this->paramSet_JPEG_QUALITY(101, Fw::ParamValid::VALID); }},
      {Setting::EXPOSURE_TIME,
       [this]() {
         this->paramSet_EXPOSURE_TIME(0x80000000U, Fw::ParamValid::VALID);
       }},
      {Setting::ANALOG_GAIN,
       [this]() { this->paramSet_ANALOG_GAIN(0.5F, Fw::ParamValid::VALID); }},
      {Setting::ANALOG_GAIN,
       [this]() { this->paramSet_ANALOG_GAIN(-1.0F, Fw::ParamValid::VALID); }},
      {Setting::ANALOG_GAIN,
       [=]() { this->paramSet_ANALOG_GAIN(nan, Fw::ParamValid::VALID); }},
      {Setting::ANALOG_GAIN,
       [=]() { this->paramSet_ANALOG_GAIN(infinity, Fw::ParamValid::VALID); }},
      {Setting::BRIGHTNESS,
       [this]() { this->paramSet_BRIGHTNESS(1.01F, Fw::ParamValid::VALID); }},
      {Setting::BRIGHTNESS,
       [this]() { this->paramSet_BRIGHTNESS(-1.01F, Fw::ParamValid::VALID); }},
      {Setting::BRIGHTNESS,
       [=]() { this->paramSet_BRIGHTNESS(nan, Fw::ParamValid::VALID); }},
      {Setting::CONTRAST,
       [this]() { this->paramSet_CONTRAST(-0.01F, Fw::ParamValid::VALID); }},
      {Setting::CONTRAST,
       [this]() { this->paramSet_CONTRAST(32.5F, Fw::ParamValid::VALID); }},
      {Setting::CONTRAST,
       [=]() { this->paramSet_CONTRAST(nan, Fw::ParamValid::VALID); }},
      {Setting::SATURATION,
       [this]() { this->paramSet_SATURATION(-0.01F, Fw::ParamValid::VALID); }},
      {Setting::SATURATION,
       [this]() { this->paramSet_SATURATION(32.5F, Fw::ParamValid::VALID); }},
      {Setting::SATURATION,
       [=]() { this->paramSet_SATURATION(infinity, Fw::ParamValid::VALID); }},
      {Setting::SHARPNESS,
       [this]() { this->paramSet_SHARPNESS(-0.01F, Fw::ParamValid::VALID); }},
      {Setting::SHARPNESS,
       [this]() { this->paramSet_SHARPNESS(16.5F, Fw::ParamValid::VALID); }},
      {Setting::SHARPNESS,
       [=]() { this->paramSet_SHARPNESS(nan, Fw::ParamValid::VALID); }},
      {Setting::SETTLE_FRAMES,
       [this]() { this->paramSet_SETTLE_FRAMES(1001, Fw::ParamValid::VALID); }},
      {Setting::SETTLE_FRAMES,
       [this]() {
         this->paramSet_SETTLE_FRAMES(0xFFFFFFFF, Fw::ParamValid::VALID);
       }},
      {Setting::FRAME_TIMEOUT,
       [this]() { this->paramSet_FRAME_TIMEOUT(0, Fw::ParamValid::VALID); }},
      {Setting::FRAME_TIMEOUT,
       [this]() {
         this->paramSet_FRAME_TIMEOUT(15001, Fw::ParamValid::VALID);
       }},
      {Setting::IMAGE_SIZE_LIMIT,
       [this]() { this->paramSet_IMAGE_SIZE_LIMIT(1, Fw::ParamValid::VALID); }},
      {Setting::IMAGE_SIZE_LIMIT,
       [this]() {
         this->paramSet_IMAGE_SIZE_LIMIT(1023, Fw::ParamValid::VALID);
       }},
      {Setting::IMAGE_SIZE_LIMIT,
       [this]() {
         this->paramSet_IMAGE_SIZE_LIMIT(0x4000001, Fw::ParamValid::VALID);
       }},
      {Setting::IMAGE_SIZE_LIMIT,
       [this]() {
         this->paramSet_IMAGE_SIZE_LIMIT(0xFFFFFFFF, Fw::ParamValid::VALID);
       }},
  };
  for (const Case &testCase : cases) {
    SCOPED_TRACE(testCase.setting);
    this->setNominal();
    testCase.set();
    this->loadParameters();
    this->takeImage();
    // The camera is not touched and no container is requested
    this->assertFailure(FailReason::INVALID_SETTING, FailStep::SETTINGS, 0,
                        false);
    ASSERT_EVENTS_SIZE(3);
    ASSERT_EVENTS_InvalidSetting_SIZE(1);
    ASSERT_EVENTS_InvalidSetting(0, testCase.setting);
    ASSERT_PRODUCT_GET_SIZE(0);
  }

  // Every setting out of range is named, in the order of the enumeration
  this->setNominal();
  this->paramSet_JPEG_QUALITY(0, Fw::ParamValid::VALID);
  this->paramSet_IMAGE_HEIGHT(7, Fw::ParamValid::VALID);
  this->paramSet_SHARPNESS(99.0F, Fw::ParamValid::VALID);
  this->loadParameters();
  this->takeImage();
  this->assertFailure(FailReason::INVALID_SETTING, FailStep::SETTINGS, 0,
                      false);
  ASSERT_EVENTS_SIZE(5);
  ASSERT_EVENTS_InvalidSetting_SIZE(3);
  ASSERT_EVENTS_InvalidSetting(0, Setting::IMAGE_HEIGHT);
  ASSERT_EVENTS_InvalidSetting(1, Setting::JPEG_QUALITY);
  ASSERT_EVENTS_InvalidSetting(2, Setting::SHARPNESS);
  this->setNominal();
  this->takeImage();
  this->assertSuccess(1920, 1080);
}

void RpiCameraManagerTester::testSettingLimits() {
  // The ends of every range are accepted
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
  this->takeImage();
  this->assertSuccess(2, 2);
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
  this->paramSet_SETTLE_FRAMES(1000, Fw::ParamValid::VALID);
  this->paramSet_FRAME_TIMEOUT(15000, Fw::ParamValid::VALID);
  // The automatic limit of this size is 2 GiB: its request is checked without
  // a buffer, and the capture with a small limit
  this->loadParameters();
  this->m_noBuffer = true;
  this->takeImage();
  ASSERT_PRODUCT_GET_SIZE(1);
  ASSERT_PRODUCT_GET(
      0, CONTAINER_ID,
      Fw::DpContainer::getPacketSizeForDataSize(JPEG_OFFSET + 2145190536U));
  this->assertFailure(FailReason::NO_CONTAINER, FailStep::CONTAINER, 0);
  this->m_noBuffer = false;
  this->paramSet_IMAGE_SIZE_LIMIT(1024, Fw::ParamValid::VALID);
  this->loadParameters();
  this->m_camera.imageSize = 1024;
  this->takeImage();
  this->assertSuccess(65500, 65500);
  ASSERT_EQ(this->m_camera.settings.exposureTime, 0x7FFFFFFFU);
  ASSERT_EQ(this->m_camera.quality, 100U);
  ASSERT_EQ(this->m_camera.settleFrames, 1000U);
  ASSERT_EQ(this->m_camera.frameTimeout, 15000U);
}

void RpiCameraManagerTester::testNoCamera() {
  // The code is carried: -ENOSYS (-38) tells a build without the camera
  // libraries from a detached camera
  this->m_camera.status[FakeCamera::DETECT] = Camera::Status::NO_CAMERA;
  this->m_camera.code[FakeCamera::DETECT] = -38;
  this->takeImage();
  this->assertFailure(FailReason::NO_CAMERA, FailStep::DETECT, -38);
  // Nothing after detect is asked of the camera, which is still released
  ASSERT_EQ(this->m_camera.logSize, 3U);
  ASSERT_EQ(this->m_camera.log[0], FakeCamera::DETECT);
  // The camera is attached again
  this->setNominal();
  this->takeImage();
  this->assertSuccess(1920, 1080);
}

void RpiCameraManagerTester::testCameraErrors() {
  struct Case {
    FakeCamera::Call call;
    FailStep::T step;
    I32 code;
    U32 calls; //!< Calls made, with the stop and close that end the capture
  };
  const Case cases[] = {
      {FakeCamera::DETECT, FailStep::DETECT, -5, 3},
      {FakeCamera::OPEN, FailStep::OPEN, -16, 4},
      {FakeCamera::CONFIGURE, FailStep::CONFIGURE, -22, 5},
      {FakeCamera::START, FailStep::START, -12, 6},
      {FakeCamera::WAIT_FRAME, FailStep::FRAME, -61, 7},
      {FakeCamera::ENCODE, FailStep::ENCODE, 42, 8},
  };
  for (const Case &testCase : cases) {
    SCOPED_TRACE(testCase.call);
    this->setNominal();
    this->m_camera.status[testCase.call] = Camera::Status::ERROR;
    this->m_camera.code[testCase.call] = testCase.code;
    this->takeImage();
    this->assertFailure(FailReason::CAMERA_ERROR, testCase.step, testCase.code);
    ASSERT_EQ(this->m_camera.logSize, testCase.calls);
    ASSERT_EVENTS_SIZE(2);
    // The next capture does not depend on the failure
    this->setNominal();
    this->takeImage();
    this->assertSuccess(1920, 1080);
  }
}

void RpiCameraManagerTester::testFrameTimeout() {
  this->m_camera.status[FakeCamera::WAIT_FRAME] = Camera::Status::TIMEOUT;
  this->m_camera.code[FakeCamera::WAIT_FRAME] = -7;
  this->captureFails(FailReason::TIMEOUT, FailStep::FRAME, -7);
}

void RpiCameraManagerTester::testNoContainer() {
  this->m_noBuffer = true;
  this->takeImage();
  this->assertFailure(FailReason::NO_CONTAINER, FailStep::CONTAINER, 0);
  // The frame was taken, the encoder was not run
  ASSERT_EQ(this->m_camera.logSize, 7U);
  ASSERT_EQ(this->m_camera.log[4], FakeCamera::WAIT_FRAME);
  ASSERT_PRODUCT_GET_SIZE(1);
  ASSERT_PRODUCT_GET(0, CONTAINER_ID, this->requestSize(1920, 1080));
  // A buffer is free again
  this->setNominal();
  this->takeImage();
  this->assertSuccess(1920, 1080);
}

void RpiCameraManagerTester::testShortContainer() {
  // A buffer manager that hands out a buffer with no room for an image: the
  // encoder is not run
  const FwSizeType requested = this->requestSize(1920, 1080);
  const FwSizeType noRoom[] = {requested - Fw::DpContainer::MIN_PACKET_SIZE -
                                   JPEG_OFFSET,
                               requested - Fw::DpContainer::MIN_PACKET_SIZE};
  for (const FwSizeType shortBy : noRoom) {
    SCOPED_TRACE(shortBy);
    this->setNominal();
    this->m_shortBy = shortBy;
    this->takeImage();
    this->assertFailure(FailReason::NO_CONTAINER, FailStep::CONTAINER, 0);
    ASSERT_EQ(this->m_camera.logSize, 7U);
  }
  // One byte of room: the encoder is given exactly that byte
  this->setNominal();
  this->m_shortBy =
      requested - Fw::DpContainer::MIN_PACKET_SIZE - JPEG_OFFSET - 1;
  this->m_camera.imageSize = 1;
  this->takeImage();
  ASSERT_EQ(this->m_camera.encodeCapacity, 1U);
  this->assertSuccess(1920, 1080);
}

void RpiCameraManagerTester::testImageTooLarge() {
  this->paramSet_IMAGE_SIZE_LIMIT(4096, Fw::ParamValid::VALID);
  this->loadParameters();
  // One byte more than the limit
  this->m_camera.imageSize = 4097;
  this->takeImage();
  this->assertFailure(FailReason::IMAGE_TOO_LARGE, FailStep::ENCODE, 0);
  ASSERT_EQ(this->m_camera.logSize, 8U);
  ASSERT_EQ(this->m_camera.encodeCapacity, 4096U);
  // Exactly the limit fits
  this->m_camera.imageSize = 4096;
  this->takeImage();
  this->assertSuccess(1920, 1080);
}

void RpiCameraManagerTester::testImageSizeLimit() {
  // 0: the request follows the image size
  this->paramSet_IMAGE_WIDTH(640, Fw::ParamValid::VALID);
  this->paramSet_IMAGE_HEIGHT(480, Fw::ParamValid::VALID);
  this->loadParameters();
  this->takeImage();
  this->assertSuccess(640, 480);
  ASSERT_EQ(this->m_camera.encodeCapacity, 640U * 480U / 2U + 65536U);
  // Else the request is the limit, at both ends of its range
  const U32 limits[] = {1024, 0x4000000};
  for (const U32 limit : limits) {
    SCOPED_TRACE(limit);
    this->paramSet_IMAGE_SIZE_LIMIT(limit, Fw::ParamValid::VALID);
    this->loadParameters();
    this->m_camera.imageSize = 1024;
    this->takeImage();
    this->assertSuccess(640, 480);
    ASSERT_EQ(this->m_camera.encodeCapacity, limit);
  }
}

void RpiCameraManagerTester::testEmptyImage() {
  this->m_camera.imageSize = 0;
  this->captureFails(FailReason::CAMERA_ERROR, FailStep::ENCODE, 0);
}

void RpiCameraManagerTester::testOversizedReport() {
  // A camera interface that reports more bytes than it was given room for
  this->m_camera.lie = FakeCamera::Lie::MORE_THAN_CAPACITY;
  this->captureFails(FailReason::CAMERA_ERROR, FailStep::ENCODE, 0);
}

void RpiCameraManagerTester::testContainerLayout() {
  // The records the component writes by hand are, byte for byte, what the
  // generated functions serializeRecord_ImageInfoRecord and
  // serializeRecord_JpegRecord write
  this->paramSet_JPEG_QUALITY(77, Fw::ParamValid::VALID);
  this->loadParameters();
  this->m_camera.frameInfo = {12345, 3.5F};
  this->m_camera.imageSize = 3000;
  this->m_camera.fill = 0x3C;
  this->takeImage();
  this->assertSuccess(1920, 1080);
  const Fw::Buffer sent = this->productSendHistory->at(0).buffer;

  std::vector<U8> standardStorage(static_cast<size_t>(sent.getSize()),
                                  BUFFER_FILL);
  const Fw::Buffer standardBuffer(standardStorage.data(), sent.getSize());
  RpiCameraManager::DpContainer standard(CONTAINER_ID, standardBuffer, ID_BASE);
  const ImageInfo info(1920, 1080, 77, 12345, 3.5F);
  ASSERT_EQ(standard.serializeRecord_ImageInfoRecord(info),
            Fw::FW_SERIALIZE_OK);
  const std::vector<U8> jpeg(3000, 0x3C);
  ASSERT_EQ(standard.serializeRecord_JpegRecord(jpeg.data(), 3000),
            Fw::FW_SERIALIZE_OK);
  ASSERT_EQ(standard.getDataSize(), JPEG_OFFSET + 3000);
  const FwSizeType dataSize = standard.getDataSize();
  for (FwSizeType i = 0; i < dataSize; i++) {
    ASSERT_EQ(sent.getData()[Fw::DpContainer::DATA_OFFSET + i],
              standardStorage[Fw::DpContainer::DATA_OFFSET + i])
        << "data byte " << i;
  }
}

void RpiCameraManagerTester::testBusyDuringCapture() {
  U32 busyResponses = 0;
  // A second command arrives while the first capture waits for its frame
  this->m_camera.onWaitFrame = [this, &busyResponses]() {
    ASSERT_TRUE(this->component.m_busy);
    this->sendCmd_TAKE_IMAGE(TEST_INSTANCE_ID, 999);
    ASSERT_CMD_RESPONSE_SIZE(1);
    ASSERT_CMD_RESPONSE(0, ID_BASE + RpiCameraManager::OPCODE_TAKE_IMAGE, 999,
                        Fw::CmdResponse::EXECUTION_ERROR);
    ASSERT_EVENTS_CaptureFailed_SIZE(1);
    ASSERT_EVENTS_CaptureFailed(0, FailReason::BUSY, FailStep::RECEIVE, 0);
    ASSERT_TLM_CaptureFailures_SIZE(1);
    ASSERT_TLM_CaptureFailures(0, 1);
    // Nothing was queued for the refused command
    ASSERT_EQ(this->component.m_queue.getMessagesAvailable(), 0U);
    busyResponses++;
  };
  this->takeImage();
  ASSERT_EQ(busyResponses, 1U);
  // The first capture is not disturbed
  ASSERT_CMD_RESPONSE_SIZE(2);
  ASSERT_CMD_RESPONSE(1, ID_BASE + RpiCameraManager::OPCODE_TAKE_IMAGE,
                      this->m_cmdSeq, Fw::CmdResponse::OK);
  ASSERT_EVENTS_CaptureStarted_SIZE(1);
  ASSERT_EVENTS_ImageCaptured_SIZE(1);
  ASSERT_EVENTS_ImageCaptured(0, 1920, 1080, this->m_camera.imageSize);
  ASSERT_EQ(this->m_camera.logSize, 8U);
  // One product, of the first command
  ASSERT_PRODUCT_GET_SIZE(1);
  ASSERT_PRODUCT_SEND_SIZE(1);
  ASSERT_FALSE(this->component.m_busy);
  this->m_expectedCaptured++;
  this->m_expectedFailed++;
  // Afterwards a command is accepted again
  this->setNominal();
  this->takeImage();
  this->assertSuccess(1920, 1080);
}

void RpiCameraManagerTester::testQueueFull() {
  const FwSizeType depth = TEST_INSTANCE_QUEUE_DEPTH;
  // Pings fill the queue: there is no room for the capture
  for (FwSizeType i = 0; i < depth; i++) {
    this->invoke_to_pingIn(0, static_cast<U32>(i));
  }
  ASSERT_EQ(this->component.m_queue.getMessagesAvailable(), depth);
  this->m_cmdSeq++;
  this->sendCmd_TAKE_IMAGE(TEST_INSTANCE_ID, this->m_cmdSeq);
  ASSERT_CMD_RESPONSE_SIZE(1);
  ASSERT_CMD_RESPONSE(0, ID_BASE + RpiCameraManager::OPCODE_TAKE_IMAGE,
                      this->m_cmdSeq, Fw::CmdResponse::EXECUTION_ERROR);
  ASSERT_EVENTS_CaptureStarted_SIZE(0);
  ASSERT_EVENTS_CaptureFailed_SIZE(1);
  ASSERT_EVENTS_CaptureFailed(0, FailReason::BUSY, FailStep::RECEIVE, 0);
  ASSERT_TLM_CaptureFailures_SIZE(1);
  ASSERT_TLM_CaptureFailures(0, 1);
  ASSERT_EQ(this->m_camera.logSize, 0U);
  ASSERT_PRODUCT_GET_SIZE(0);
  // The refused command does not leave the component busy
  ASSERT_FALSE(this->component.m_busy);
  this->m_expectedFailed++;
  this->dispatchAll();
  ASSERT_from_pingOut_SIZE(depth);
  // One slot free is room enough: the capture runs behind the pings
  this->setNominal();
  this->clearHistory();
  this->m_camera.clearLog();
  this->m_outstanding = 0;
  for (FwSizeType i = 0; i < depth - 1; i++) {
    this->invoke_to_pingIn(0, static_cast<U32>(i));
  }
  this->m_cmdSeq++;
  this->sendCmd_TAKE_IMAGE(TEST_INSTANCE_ID, this->m_cmdSeq);
  ASSERT_EVENTS_CaptureStarted_SIZE(1);
  ASSERT_CMD_RESPONSE_SIZE(0);
  this->dispatchAll();
  this->assertSuccess(1920, 1080);
  ASSERT_from_pingOut_SIZE(depth - 1);
}

void RpiCameraManagerTester::testRepeatedCaptures() {
  for (U32 i = 0; i < 50; i++) {
    this->m_camera.imageSize = 1000 + i;
    this->takeImage();
    this->assertSuccess(1920, 1080);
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
  this->takeImage();
  this->assertSuccess(1920, 1080);
  this->m_camera.status[FakeCamera::START] = Camera::Status::ERROR;
  this->takeImage();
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

bool RpiCameraManagerTester::RandomCapture::precondition(
    const RpiCameraManagerTester &state) {
  return !state.component.m_busy;
}

void RpiCameraManagerTester::RandomCapture::action(
    RpiCameraManagerTester &state) {
  state.setNominal();
  const U32 choice = STest::Random::lowerUpper(0, 9);
  if (choice <= 4) {
    state.m_camera.imageSize = STest::Random::lowerUpper(1, 200000);
    state.m_camera.fill = static_cast<U8>(STest::Random::lowerUpper(0, 255));
    state.takeImage();
    state.assertSuccess(1920, 1080);
  } else if (choice <= 6) {
    const U32 call =
        STest::Random::lowerUpper(FakeCamera::DETECT, FakeCamera::ENCODE);
    static const FailStep::T STEPS[] = {FailStep::DETECT,    FailStep::OPEN,
                                        FailStep::CONFIGURE, FailStep::START,
                                        FailStep::FRAME,     FailStep::ENCODE};
    const I32 code = -static_cast<I32>(STest::Random::lowerUpper(1, 200));
    state.m_camera.status[call] = Camera::Status::ERROR;
    state.m_camera.code[call] = code;
    state.takeImage();
    state.assertFailure(FailReason::CAMERA_ERROR, STEPS[call], code);
  } else if (choice == 7) {
    state.paramSet_JPEG_QUALITY(
        static_cast<U8>(STest::Random::lowerUpper(101, 255)),
        Fw::ParamValid::VALID);
    state.loadParameters();
    state.takeImage();
    state.assertFailure(FailReason::INVALID_SETTING, FailStep::SETTINGS, 0,
                        false);
  } else if (choice == 8) {
    state.m_noBuffer = true;
    state.takeImage();
    state.assertFailure(FailReason::NO_CONTAINER, FailStep::CONTAINER, 0);
  } else {
    state.paramSet_IMAGE_SIZE_LIMIT(STest::Random::lowerUpper(1024, 50000),
                                    Fw::ParamValid::VALID);
    state.loadParameters();
    state.m_camera.imageSize = STest::Random::lowerUpper(50001, 200000);
    state.takeImage();
    state.assertFailure(FailReason::IMAGE_TOO_LARGE, FailStep::ENCODE, 0);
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

} // namespace RpiCamera
