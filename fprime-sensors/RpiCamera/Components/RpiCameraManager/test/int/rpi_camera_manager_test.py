"""Integration tests of RpiCamera.RpiCameraManager on a Raspberry Pi with a camera.

Run against a deployment that holds one RpiCameraManager instance:

    pytest rpi_camera_manager_test.py --dictionary <dictionary.json> \
        [--rpicam-instance <deployment>.rpiCamera] [--rpicam-dir /tmp]

The tests check events, telemetry and command responses. They cannot read the
files on the target; README.md says how to check those.
"""

import pytest
from fprime_gds.common.testing_fw import predicates

CAPTURE_TIMEOUT_S = 30


def pytest_addoption_safe(parser):
    """Options of this file; registered by conftest.py beside it"""
    parser.addoption("--rpicam-instance", default="rpiCamera", help="qualified name of the RpiCameraManager instance")
    parser.addoption("--rpicam-dir", default="/tmp", help="directory on the target the images are written to")


@pytest.fixture
def camera(request):
    return request.config.getoption("--rpicam-instance")


@pytest.fixture
def directory(request):
    return request.config.getoption("--rpicam-dir").rstrip("/")


def set_parameter(fprime_test_api, camera, name, value):
    fprime_test_api.send_and_assert_command(f"{camera}.{name}_PRM_SET", [value], max_delay=5)


@pytest.fixture
def defaults(fprime_test_api, camera):
    """The parameters the tests change, at their defaults before and after a test"""

    def restore():
        for name, value in (("IMAGE_WIDTH", 1920), ("IMAGE_HEIGHT", 1080), ("JPEG_QUALITY", 90)):
            set_parameter(fprime_test_api, camera, name, value)

    restore()
    yield
    restore()


def take_image(fprime_test_api, camera, file_name):
    """Send TAKE_IMAGE; return the ImageCaptured event of that capture"""
    fprime_test_api.clear_histories()
    fprime_test_api.send_and_assert_command(f"{camera}.TAKE_IMAGE", [file_name], max_delay=CAPTURE_TIMEOUT_S)
    fprime_test_api.assert_event_count(0, f"{camera}.CaptureFailed")
    return fprime_test_api.assert_event(f"{camera}.ImageCaptured", timeout=CAPTURE_TIMEOUT_S)


def take_image_fails(fprime_test_api, camera, file_name, reason, step):
    """Send a TAKE_IMAGE that must fail with this reason at this step"""
    fprime_test_api.clear_histories()
    fprime_test_api.send_command(f"{camera}.TAKE_IMAGE", [file_name])
    failed = fprime_test_api.assert_event(f"{camera}.CaptureFailed", timeout=CAPTURE_TIMEOUT_S)
    assert failed.get_args()[0].val == reason
    assert failed.get_args()[1].val == step
    fprime_test_api.assert_event_count(0, f"{camera}.ImageCaptured")
    return failed


def test_take_image(fprime_test_api, camera, directory, defaults):
    """RPICAM-001, 013, 014: one capture at the default size"""
    file_name = f"{directory}/rpicam-int.jpg"
    before = fprime_test_api.await_telemetry(f"{camera}.ImagesCaptured", start=0, timeout=1)
    captured = take_image(fprime_test_api, camera, file_name)
    name, width, height, size = (arg.val for arg in captured.get_args())
    assert name == file_name
    assert (width, height) == (1920, 1080)
    # A 1920 x 1080 JPEG at quality 90 of any scene is far above this
    assert size > 20000
    fprime_test_api.assert_telemetry(f"{camera}.LastImageSize", value=size, timeout=10)
    if before is not None:
        fprime_test_api.assert_telemetry(f"{camera}.ImagesCaptured", value=before.get_val() + 1, start=0, timeout=10)


def test_repeated_captures(fprime_test_api, camera, directory, defaults):
    """RPICAM-012: the camera is released after each capture, so the next one opens it again"""
    for index in range(5):
        captured = take_image(fprime_test_api, camera, f"{directory}/rpicam-int-{index}.jpg")
        assert captured.get_args()[3].val > 20000


def test_parameters_apply(fprime_test_api, camera, directory, defaults):
    """RPICAM-003: size and quality set by parameter apply to the next capture"""
    set_parameter(fprime_test_api, camera, "IMAGE_WIDTH", 1280)
    set_parameter(fprime_test_api, camera, "IMAGE_HEIGHT", 720)
    best = take_image(fprime_test_api, camera, f"{directory}/rpicam-int-q90.jpg")
    assert (best.get_args()[1].val, best.get_args()[2].val) == (1280, 720)
    set_parameter(fprime_test_api, camera, "JPEG_QUALITY", 10)
    worst = take_image(fprime_test_api, camera, f"{directory}/rpicam-int-q10.jpg")
    assert (worst.get_args()[1].val, worst.get_args()[2].val) == (1280, 720)
    # The same scene at quality 10 is a much smaller file
    assert worst.get_args()[3].val < best.get_args()[3].val / 2


def test_invalid_setting(fprime_test_api, camera, directory, defaults):
    """RPICAM-004: a parameter out of range fails the capture and is named"""
    set_parameter(fprime_test_api, camera, "JPEG_QUALITY", 0)
    take_image_fails(fprime_test_api, camera, f"{directory}/rpicam-int-bad.jpg", "INVALID_SETTING", "SETTINGS")
    invalid = fprime_test_api.assert_event(f"{camera}.InvalidSetting", start=0, timeout=5)
    assert invalid.get_args()[0].val == "JPEG_QUALITY"
    set_parameter(fprime_test_api, camera, "JPEG_QUALITY", 90)
    take_image(fprime_test_api, camera, f"{directory}/rpicam-int-good.jpg")


def test_bad_path(fprime_test_api, camera, directory, defaults):
    """RPICAM-008, 012: a file that cannot be opened fails the capture; the next capture succeeds"""
    take_image_fails(fprime_test_api, camera, "/rpicam-no-such-dir/a.jpg", "FILE_ERROR", "FILE_OPEN")
    fprime_test_api.assert_event(
        f"{camera}.CaptureFailed", args=["FILE_ERROR", "FILE_OPEN", predicates.not_equal_to(0)], start=0, timeout=5
    )
    take_image(fprime_test_api, camera, f"{directory}/rpicam-int-after.jpg")
