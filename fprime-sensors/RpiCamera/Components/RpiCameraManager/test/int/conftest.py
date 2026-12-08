"""Command-line options of the RpiCameraManager integration tests"""

from rpi_camera_manager_test import pytest_addoption_safe


def pytest_addoption(parser):
    pytest_addoption_safe(parser)
