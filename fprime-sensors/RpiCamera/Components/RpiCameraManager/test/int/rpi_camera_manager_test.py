"""Integration tests of RpiCamera.RpiCameraManager on a Raspberry Pi with a camera.

Run against a deployment that holds RpiCamera.Subtopology and the standard
DataProducts subtopology:

    pytest rpi_camera_manager_test.py --dictionary <dictionary.json> \
        [--rpicam-instance RpiCamera.rpiCameraManager] [--rpicam-dp-prefix DataProducts] \
        [--rpicam-buffers 4]

The tests check events, telemetry and command responses. They cannot read the
product files on the target; README.md says how to check those.
"""

import pytest

CAPTURE_TIMEOUT_S = 30
# What the container adds to the JPEG in the product file: header, two hashes, two record headers, ImageInfo
PRODUCT_OVERHEAD_MAX = 256
PARAMETER_DEFAULTS = (
    ("IMAGE_WIDTH", 1920),
    ("IMAGE_HEIGHT", 1080),
    ("JPEG_QUALITY", 90),
    ("IMAGE_SIZE_LIMIT", 0),
)


@pytest.fixture
def camera(request):
    return request.config.getoption("--rpicam-instance")


@pytest.fixture
def products(request):
    return request.config.getoption("--rpicam-dp-prefix")


def set_parameter(fprime_test_api, camera, name, value):
    fprime_test_api.send_and_assert_command(f"{camera}.{name}_PRM_SET", [value], max_delay=5)


def set_accumulator_mode(fprime_test_api, products, mode):
    fprime_test_api.send_and_assert_command(f"{products}.dpBufferAccumulator.BA_SetMode", [mode], max_delay=5)


@pytest.fixture
def defaults(fprime_test_api, camera, products):
    """The state the tests change, at its default before and after a test"""

    def restore():
        for name, value in PARAMETER_DEFAULTS:
            set_parameter(fprime_test_api, camera, name, value)
        set_accumulator_mode(fprime_test_api, products, "DRAIN")

    restore()
    yield
    restore()


def take_image(fprime_test_api, camera, products, written=True):
    """Send TAKE_IMAGE; return (width, height, size) of the ImageCaptured event of that capture.

    written: the product must also be written by DpWriter, with a size that fits the JPEG.
    """
    fprime_test_api.clear_histories()
    fprime_test_api.send_and_assert_command(f"{camera}.TAKE_IMAGE", [], max_delay=CAPTURE_TIMEOUT_S)
    fprime_test_api.assert_event_count(0, f"{camera}.CaptureFailed")
    captured = fprime_test_api.assert_event(f"{camera}.ImageCaptured", start=0, timeout=CAPTURE_TIMEOUT_S)
    width, height, size = (arg.val for arg in captured.get_args())
    if written:
        file_written = fprime_test_api.assert_event(f"{products}.dpWriter.FileWritten", start=0, timeout=10)
        file_size = file_written.get_args()[0].val
        assert size < file_size <= size + PRODUCT_OVERHEAD_MAX
    return width, height, size


def take_image_fails(fprime_test_api, camera, reason, step):
    """Send a TAKE_IMAGE that must fail with this reason at this step"""
    fprime_test_api.clear_histories()
    fprime_test_api.send_command(f"{camera}.TAKE_IMAGE", [])
    failed = fprime_test_api.assert_event(f"{camera}.CaptureFailed", start=0, timeout=CAPTURE_TIMEOUT_S)
    assert failed.get_args()[0].val == reason
    assert failed.get_args()[1].val == step
    fprime_test_api.assert_event_count(0, f"{camera}.ImageCaptured")
    return failed


def test_take_image(fprime_test_api, camera, products, defaults):
    """RPICAM-001, 013, 014: one capture at the default size, recorded as a product file"""
    before = fprime_test_api.await_telemetry(f"{camera}.ImagesCaptured", start=0, timeout=1)
    width, height, size = take_image(fprime_test_api, camera, products)
    assert (width, height) == (1920, 1080)
    # A 1920 x 1080 JPEG at quality 90 of any scene is far above this
    assert size > 20000
    fprime_test_api.assert_telemetry(f"{camera}.LastImageSize", value=size, timeout=10)
    if before is not None:
        fprime_test_api.assert_telemetry(f"{camera}.ImagesCaptured", value=before.get_val() + 1, start=0, timeout=10)


@pytest.mark.parametrize("size", [(4608, 2592), (1920, 1080), (640, 480)])
def test_image_sizes(fprime_test_api, camera, products, defaults, size):
    """RPICAM-001, 003: full resolution of a Camera Module 3, HD and a small image"""
    set_parameter(fprime_test_api, camera, "IMAGE_WIDTH", size[0])
    set_parameter(fprime_test_api, camera, "IMAGE_HEIGHT", size[1])
    width, height, _ = take_image(fprime_test_api, camera, products)
    assert (width, height) == size


def test_repeated_captures(fprime_test_api, camera, products, defaults, request):
    """RPICAM-012, 018: the camera is released and the buffer returned after each capture.

    More captures than the deployment has buffers: a buffer that did not come back fails one.
    """
    for _ in range(request.config.getoption("--rpicam-buffers") + 2):
        _, _, size = take_image(fprime_test_api, camera, products)
        assert size > 20000


def test_parameters_apply(fprime_test_api, camera, products, defaults):
    """RPICAM-003: size and quality set by parameter apply to the next capture"""
    set_parameter(fprime_test_api, camera, "IMAGE_WIDTH", 1280)
    set_parameter(fprime_test_api, camera, "IMAGE_HEIGHT", 720)
    best = take_image(fprime_test_api, camera, products)
    assert best[:2] == (1280, 720)
    set_parameter(fprime_test_api, camera, "JPEG_QUALITY", 10)
    worst = take_image(fprime_test_api, camera, products)
    assert worst[:2] == (1280, 720)
    # The same scene at quality 10 is a much smaller image
    assert worst[2] < best[2] / 2


def test_invalid_setting(fprime_test_api, camera, products, defaults):
    """RPICAM-004: a parameter out of range fails the capture and is named"""
    set_parameter(fprime_test_api, camera, "JPEG_QUALITY", 0)
    take_image_fails(fprime_test_api, camera, "INVALID_SETTING", "SETTINGS")
    invalid = fprime_test_api.assert_event(f"{camera}.InvalidSetting", start=0, timeout=5)
    assert invalid.get_args()[0].val == "JPEG_QUALITY"
    set_parameter(fprime_test_api, camera, "JPEG_QUALITY", 90)
    take_image(fprime_test_api, camera, products)


def test_image_too_large(fprime_test_api, camera, products, defaults, request):
    """RPICAM-009, 012, 018: a JPEG above the limit fails the capture, and its buffer is returned"""
    # An HD image at quality 90 is far above 1024 bytes
    set_parameter(fprime_test_api, camera, "IMAGE_SIZE_LIMIT", 1024)
    # More failures than there are buffers: a buffer that is not returned ends in NO_CONTAINER
    for _ in range(request.config.getoption("--rpicam-buffers") + 1):
        take_image_fails(fprime_test_api, camera, "IMAGE_TOO_LARGE", "ENCODE")
        fprime_test_api.assert_event_count(0, f"{products}.dpWriter.FileWritten")
    set_parameter(fprime_test_api, camera, "IMAGE_SIZE_LIMIT", 0)
    take_image(fprime_test_api, camera, products)


def test_accumulate_and_drain(fprime_test_api, camera, products, defaults, request):
    """RPICAM-008, 012, 018: products held by the accumulator empty the pool; draining frees it"""
    buffers = request.config.getoption("--rpicam-buffers")
    set_accumulator_mode(fprime_test_api, products, "ACCUMULATE")
    for _ in range(buffers):
        take_image(fprime_test_api, camera, products, written=False)
        fprime_test_api.assert_event_count(0, f"{products}.dpWriter.FileWritten")
    # Every buffer is held: the next capture finds none
    take_image_fails(fprime_test_api, camera, "NO_CONTAINER", "CONTAINER")
    fprime_test_api.clear_histories()
    set_accumulator_mode(fprime_test_api, products, "DRAIN")
    # The held products are written, one by one
    fprime_test_api.await_event_count(buffers, f"{products}.dpWriter.FileWritten", timeout=30)
    fprime_test_api.assert_event_count(buffers, f"{products}.dpWriter.FileWritten")
    take_image(fprime_test_api, camera, products)
