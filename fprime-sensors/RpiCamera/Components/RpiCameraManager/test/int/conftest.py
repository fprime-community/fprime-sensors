"""Command-line options of the RpiCameraManager integration tests"""


def pytest_addoption(parser):
    parser.addoption("--rpicam-instance", default="rpiCamera", help="qualified name of the RpiCameraManager instance")
    parser.addoption("--rpicam-dir", default="/tmp", help="directory on the target the images are written to")
