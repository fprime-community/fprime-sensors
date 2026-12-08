"""Command-line options of the RpiCameraManager integration tests"""


def pytest_addoption(parser):
    parser.addoption(
        "--rpicam-instance",
        default="RpiCamera.rpiCameraManager",
        help="qualified name of the RpiCameraManager instance",
    )
    parser.addoption(
        "--rpicam-dp-prefix",
        default="DataProducts",
        help="qualified name in front of dpWriter, dpMgr and dpBufferAccumulator of the standard subtopology",
    )
    parser.addoption(
        "--rpicam-buffers",
        type=int,
        default=4,
        help="number of data product buffers of the deployment (dpBufferStoreCount)",
    )
