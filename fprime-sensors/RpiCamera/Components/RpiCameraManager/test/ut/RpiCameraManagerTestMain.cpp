// ======================================================================
// \title  RpiCameraManagerTestMain.cpp
// \brief  cpp file for RpiCameraManager component test main function
// ======================================================================

#include "STest/Random/Random.hpp"
#include "fprime-sensors/RpiCamera/Components/RpiCameraManager/test/ut/RpiCameraManagerTester.hpp"

#define RPICAMERA_TEST(NAME)                                                   \
  TEST(RpiCameraManager, NAME) {                                               \
    RpiCamera::RpiCameraManagerTester tester;                                  \
    tester.test##NAME();                                                       \
  }

RPICAMERA_TEST(NominalCapture)
RPICAMERA_TEST(DefaultSettings)
RPICAMERA_TEST(SettingsApplied)
RPICAMERA_TEST(InvalidSettings)
RPICAMERA_TEST(SettingLimits)
RPICAMERA_TEST(NoCamera)
RPICAMERA_TEST(CameraErrors)
RPICAMERA_TEST(FrameTimeout)
RPICAMERA_TEST(NoContainer)
RPICAMERA_TEST(ShortContainer)
RPICAMERA_TEST(ImageTooLarge)
RPICAMERA_TEST(ImageSizeLimit)
RPICAMERA_TEST(EmptyImage)
RPICAMERA_TEST(OversizedReport)
RPICAMERA_TEST(ContainerLayout)
RPICAMERA_TEST(BusyDuringCapture)
RPICAMERA_TEST(QueueFull)
RPICAMERA_TEST(RecoveryAfterFailure)
RPICAMERA_TEST(RepeatedCaptures)
RPICAMERA_TEST(Telemetry)
RPICAMERA_TEST(Ping)
RPICAMERA_TEST(RandomSequences)

int main(int argc, char **argv) {
  ::testing::InitGoogleTest(&argc, argv);
  STest::Random::seed();
  return RUN_ALL_TESTS();
}
